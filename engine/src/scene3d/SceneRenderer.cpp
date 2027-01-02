// =============================================================================
//  Aurea / scene3d / SceneRenderer.cpp
// =============================================================================
#include "aurea/scene3d/SceneRenderer.hpp"
#include "aurea/scene3d/EnvironmentJob.hpp"
#include "aurea/scene3d/MorphDeformation.hpp"
#include "aurea/scene3d/GroundPlacement.hpp"
#include "aurea/scene3d/MaterialOverrideKey.hpp"
#include "aurea/scene3d/MetalFinishes.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/rig/Ik.hpp"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <tuple>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <new>

namespace aurea::scene3d {
namespace {
struct ScenePairHash {
    template<class A, class B>
    usize operator()(const std::pair<A, B>& key) const noexcept {
        const usize a = std::hash<A>{}(key.first), b = std::hash<B>{}(key.second);
        return a ^ (b + 0x9e3779b9u + (a << 6) + (a >> 2));
    }
};

// Most mobile scenes use only a handful of materials. Keep those lookups
// on the stack, then use full-key hashing for large imported models.
template<class K, class V, class Hash = std::hash<K>>
class SceneLookup {
    std::array<std::pair<K, V>, 8> small_{};
    usize count_ = 0;
    std::unordered_map<K, V, Hash> overflow_;
public:
    const V* find(const K& key) const {
        for (usize i = 0; i < count_; ++i) if (small_[i].first == key) return &small_[i].second;
        const auto entry = overflow_.find(key);
        return entry == overflow_.end() ? nullptr : &entry->second;
    }
    void emplace(const K& key, const V& value) {
        if (count_ < small_.size()) small_[count_++] = {key, value};
        else overflow_.emplace(key, value);
    }
};

/// Opacos da frente para trás, para o teste de profundidade poupar o sombreamento
/// do que fica escondido. Só troca a ordem de dois desenhos quando as caixas deles
/// no mundo NÃO se tocam: sem superfícies em comum não há empate de profundidade,
/// e a imagem é a mesma. Skin e morph (caixa inválida) não saem do lugar.
template <class DrawT>
void front_to_back(std::vector<DrawT>& draws) {
    const usize n = draws.size();
    if (n < 2 || n > 256) return;
    // Desenhos iguais e vizinhos vão virar um só (instâncias): a ordem fica.
    for (usize i = 1; i < n; ++i)
        if (draws[i].prim == draws[i - 1].prim && draws[i].block == draws[i - 1].block) return;
    const auto apart = [](const DrawT& a, const DrawT& b) {
        if (!a.box.valid() || !b.box.valid()) return false;
        const Vec3 gap = (a.box.extent() + b.box.extent()) * 1e-3f;
        return a.box.max.x + gap.x < b.box.min.x || b.box.max.x + gap.x < a.box.min.x
            || a.box.max.y + gap.y < b.box.min.y || b.box.max.y + gap.y < a.box.min.y
            || a.box.max.z + gap.z < b.box.min.z || b.box.max.z + gap.z < a.box.min.z;
    };
    const auto nearest = [](const DrawT& d) { return d.viewDepth - (d.box.valid() ? d.box.extent().length() * 0.5f : 0.0f); };
    // Inserção estável: cada desenho sobe enquanto o de cima está atrás dele e longe dele.
    for (usize i = 1; i < n; ++i) {
        usize j = i;
        const f32 own = nearest(draws[i]);
        while (j > 0 && own < nearest(draws[j - 1]) && apart(draws[i], draws[j - 1])) --j;
        if (j != i) std::rotate(draws.begin() + static_cast<std::ptrdiff_t>(j), draws.begin() + static_cast<std::ptrdiff_t>(i), draws.begin() + static_cast<std::ptrdiff_t>(i) + 1);
    }
}

// Bloco de parâmetros (std140) — espelho exato de shaders/scene3d/common/scene.glsl.
struct alignas(16) SceneBlock {
    Mat4 viewProj;
    Vec4 cameraPos;
    Vec4 envParams;
    Vec4 skyColor;
    Vec4 groundColor;
    Vec4 lightCount;
    Vec4 lightPos[4];
    Vec4 lightColor[4];
    Vec4 lightSpot[4];
    Vec4 lightSpot2[4];
    Vec4 baseColor;
    Vec4 emissive;
    Vec4 mr;
    Vec4 alpha;
    Vec4 uvXform[5];
    Vec4 uvRot0;
    Vec4 uvRot1;
    i32  uvSet0[4];
    i32  uvSet1[4];
    i32  texMask0[4];
    i32  texMask1[4];
    Mat4 shadowMatrix;      ///< uv/profundidade do mapa ← mundo
    Vec4 shadowParams;      ///< x = amostras do PCF (0 = sem sombra), y = texel (uv), z = viés, w = índice da luz
    Vec4 clearcoat;         ///< x = verniz, y = rugosidade do verniz, z = IOR, w = força do specular
    Vec4 specularColor;     ///< rgb = cor do specular dielétrico, w = transmissão
    Vec4 shadowParams2;     ///< x = k da penumbra, y = normal offset (mundo), z = S/R, w = amostras de bloqueador
    Vec4 aoParams;          ///< 0.4.6 GTAO: x = ligada, y = 1 + luz com sombra de contato (0 = nenhuma), zw = 1/tamanho do alvo
    Vec4 localShadow[2];    ///< 0.4.6: x = 1º tile, y = 0 ponto / 1 spot, z = perto, w = longe
    Vec4 localShadowPos[2]; ///< xyz = posição, w = tan(meio ângulo) do spot
    Vec4 localShadowDir[2]; ///< xyz = frente do spot, w = viés
    Vec4 localAtlas;        ///< x = colunas, y = linhas, z = 1/lado do tile, w = ligado
    Vec4 metalFinish;       ///< anisotropia, direção (rad), intensidade, padrão + 1 (0 = desligado)
    // 1.2.0 F2: traçado de raios (beta) — só o pbr_rt.frag lê. Zero = desligado.
    Vec4 rtProbe;           ///< xyz = centro da sonda, w = 1 ligada
    Vec4 rtBoxMin;          ///< xyz = caixa da cena, w = níveis de desfoque
    Vec4 rtBoxMax;          ///< xyz, w = lado da face do nível 0 (px)
    Vec4 rtParams;          ///< força do GI, passos do reflexo, direções e passos difusos
    Vec4 rtParams2;         ///< bloqueadores e PCF locais, raio da luz local, espessura do vidro
    Vec4 rtLocalShadow[2];  ///< 3ª e 4ª sombras locais (formato de localShadow)
    Vec4 rtLocalShadowPos[2];
    Vec4 rtLocalShadowDir[2];
    Vec4 rtParams3;         ///< x = emissivos como luzes de área (0..4)
    Vec4 rtEmitPos[4];      ///< xyz = centro, w = raio (mundo)
    Vec4 rtEmitColor[4];    ///< rgb = radiância da emissão
    // Material avançado (pbr_adv*.frag, pbr_surface*.frag). Zero nos outros.
    Vec4 lobes;             ///< anisotropia, direção (rad), subsuperfície
    Vec4 sheen;             ///< rgb = cor da penugem, w = rugosidade dela
    Vec4 film;              ///< iridescência, IOR do filme, espessura (nm)
    Vec4 volume;            ///< rgb = cor do meio numa espessura, w = espessura (mundo)
    Vec4 glass;             ///< dispersão, níveis do fundo (0 = sem), tamanho do nível 0 (px)
    Vec4 surface;           ///< desenho, força, escala, escala das imperfeições
    Vec4 surfaceColor;      ///< rgb = segunda cor do desenho
    Vec4 surfaceFrame;      ///< posição da malha → espaço do desenho (o objeto mede ~1)
    Vec4 wear;              ///< riscos, poeira, digitais, desgaste
    Vec4 rtLight;           ///< luz rebatida em meia resolução: ligada, tamanho (px), modo do passe
};
static_assert(sizeof(SceneBlock) <= binding::kMaxUniformBytes, "bloco da cena 3D maior que o limite de uniform");

/// O fragmento que o material pede. O avançado só entra quando algum canal dele
/// faz diferença: material comum continua no pbr.frag (e no mesmo pipeline).
enum class MaterialShader : u8 { Basic, Lobes, Surface };
f32 lobe(const Material& m, MaterialLobe id) noexcept {
    const u32 i = lobe_index(id);
    return m.lobeMask & (1u << i) ? m.lobes[i] : kLobeRanges[i].neutral;
}
MaterialShader material_shader(const GpuMaterial& gm) noexcept {
    const Material& m = gm.factors;
    if (m.unlit || m.holdout || m.toon) return MaterialShader::Basic;
    if (m.lobeMask) {
        if (m.surface.pattern != SurfacePattern::None && lobe(m, MaterialLobe::PatternAmount) > 0.0f) return MaterialShader::Surface;
        for (const MaterialLobe id : {MaterialLobe::Scratches, MaterialLobe::Dust, MaterialLobe::Fingerprints, MaterialLobe::Wear})
            if (lobe(m, id) > 0.0f) return MaterialShader::Surface;
        for (const MaterialLobe id : {MaterialLobe::Clearcoat, MaterialLobe::Transmission, MaterialLobe::Sheen, MaterialLobe::Anisotropy,
                                      MaterialLobe::Iridescence, MaterialLobe::Subsurface})
            if (lobe(m, id) > 0.0f) return MaterialShader::Lobes;
    }
    // Material da biblioteca: as texturas do arquivo ficam de fora (só o avançado sabe).
    return has_library_surface(gm.finishProfile) ? MaterialShader::Lobes : MaterialShader::Basic;
}
ShaderId material_fragment(MaterialShader s, bool rt, bool advancedRt) noexcept {
    if (rt) return s == MaterialShader::Surface ? ShaderId::scene3d_pbr_pbr_surface_rt_frag
                 : s == MaterialShader::Lobes || advancedRt ? ShaderId::scene3d_pbr_pbr_adv_rt_frag : ShaderId::scene3d_pbr_pbr_rt_frag;
    return s == MaterialShader::Surface ? ShaderId::scene3d_pbr_pbr_surface_frag
         : s == MaterialShader::Lobes ? ShaderId::scene3d_pbr_pbr_adv_frag : ShaderId::scene3d_pbr_pbr_frag;
}
/// Níveis de desfoque do fundo do vidro (o lado cai pela metade em cada um).
constexpr u32 kGlassLevels = 6;
// A nuvem 3D (common/cloud_block.glsl) usa os bytes de `alpha` em diante, até
// `metalFinish`; os campos do traçado de raios (F2) vêm depois e ela não lê.
static_assert(offsetof(SceneBlock, rtProbe) - offsetof(SceneBlock, alpha) == sizeof(Vec4) * cloud3d::kBlockVec4,
              "o bloco da nuvem 3D tem de caber exatamente entre alpha e o traçado de raios");

struct MeshPush {
    Mat4 model;
    Vec4 normalCol[3];
};
static_assert(sizeof(MeshPush) <= binding::kPushConstantBytes, "push constants da malha");

struct ShadingVertex {
    f32 normal[3];
    f32 tangent[4];
    f32 uv0[2];
    f32 uv1[2];
    u32 color;
};
static_assert(sizeof(ShadingVertex) == kMeshShadingStride, "fluxo de shading");

struct SkinVertex {
    u16 joints[4];
    u16 weights[4];
};
static_assert(sizeof(SkinVertex) == kMeshSkinStride, "fluxo de skin");

const GpuMaterial* cutout_material(const GpuMaterial* material) noexcept {
    return material && material->factors.alphaMode == AlphaMode::Mask ? material : nullptr;
}

void bind_cutout(CommandList& cmd, const GpuMaterial& material, TextureHandle white,
                 SamplerHandle linearClamp, BufferHandle shading, usize offset) noexcept {
    const auto& m = material.factors;
    const TextureRef& tex = m.baseColorTex;
    const Vec4 uniforms[] = {
        {m.baseColor.w, m.alphaCutoff, tex.texCoord == 1 ? 1.0f : 0.0f, tex.rotation},
        {tex.offset.x, tex.offset.y, tex.scale.x, tex.scale.y},
    };
    cmd.set_uniforms(uniforms, sizeof(uniforms));
    cmd.bind_texture(0, material.tex[0].valid() ? material.tex[0] : white,
                     material.samp[0].valid() ? material.samp[0] : linearClamp);
    cmd.bind_vertex_buffer(1, shading, offset);
}

u32 mip_count(u32 w, u32 h) noexcept {
    u32 n = 1;
    while ((w | h) >> n) ++n;
    return n;
}

SamplerDesc::Wrap to_desc(Wrap w) noexcept {
    return w == Wrap::Clamp ? SamplerDesc::Wrap::ClampToEdge
         : w == Wrap::Mirror ? SamplerDesc::Wrap::MirroredRepeat : SamplerDesc::Wrap::Repeat;
}

/// Inversa transposta do 3×3 (matriz de normais), em colunas.
void normal_matrix(const Mat4& m, Vec4 out[3]) noexcept {
    const Vec3 a{m.col[0].x, m.col[0].y, m.col[0].z};
    const Vec3 b{m.col[1].x, m.col[1].y, m.col[1].z};
    const Vec3 c{m.col[2].x, m.col[2].y, m.col[2].z};
    const Vec3 r0 = b.cross(c), r1 = c.cross(a), r2 = a.cross(b);
    const f32 det = a.dot(r0);
    const f32 inv = std::fabs(det) > 1e-30f ? 1.0f / det : 0.0f;
    // (M⁻¹)ᵀ = cofatores / det; as colunas da transposta da inversa são r0, r1, r2.
    out[0] = Vec4{r0.x * inv, r0.y * inv, r0.z * inv, 0.0f};
    out[1] = Vec4{r1.x * inv, r1.y * inv, r1.z * inv, 0.0f};
    out[2] = Vec4{r2.x * inv, r2.y * inv, r2.z * inv, 0.0f};
}

/// Caixa totalmente fora do frustum (clip com Z reverso e far infinito).
bool outside_frustum(const Mat4& clipFromLocal, const Aabb& b, f32 nearZ) noexcept {
    if (!b.valid()) return false;
    // Reject only when the same plane excludes every corner. Test opposite
    // corners first so visible and intersecting boxes can finish early.
    u32 outside = 31u;
    for (int i : {0, 7, 1, 6, 2, 5, 3, 4}) {
        const Vec3 p{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
        const Vec4 c = clipFromLocal * Vec4{p, 1.0f};
        outside &= static_cast<u32>(c.x < -c.w) | (static_cast<u32>(c.x > c.w) << 1)
                | (static_cast<u32>(c.y < -c.w) << 2) | (static_cast<u32>(c.y > c.w) << 3)
                | (static_cast<u32>(c.w < nearZ) << 4);
        if (!outside) return false;
    }
    return true;
}

// Local shadow faces use ordinary homogeneous depth, including the far
// plane. Reject only if the entire rigid primitive is outside one plane.
bool outside_shadow_face(const Mat4& clipFromLocal, const Aabb& b) noexcept {
    if (!b.valid()) return false;
    const Vec4 c = clipFromLocal * Vec4{b.center(), 1.0f};
    const Vec3 h = b.extent() * 0.5f;
    const Vec4& x = clipFromLocal.col[0];
    const Vec4& y = clipFromLocal.col[1];
    const Vec4& z = clipFromLocal.col[2];
    auto radius = [h](f32 nx, f32 ny, f32 nz) {
        return std::fabs(nx) * h.x + std::fabs(ny) * h.y + std::fabs(nz) * h.z;
    };
    // Keep a numerical margin around edges shared by two cube faces.
    const f32 slack = 1e-5f * std::max(1.0f, std::fabs(c.w) + radius(x.w, y.w, z.w));
    auto outside = [&](f32 center, f32 nx, f32 ny, f32 nz) {
        return center + radius(nx, ny, nz) < -slack;
    };
    return outside(c.z, x.z, y.z, z.z) || outside(c.w - c.z, x.w - x.z, y.w - y.z, z.w - z.z)
        || outside(c.w + c.x, x.w + x.x, y.w + y.x, z.w + z.x) || outside(c.w - c.x, x.w - x.x, y.w - y.x, z.w - z.x)
        || outside(c.w + c.y, x.w + x.y, y.w + y.y, z.w + z.y) || outside(c.w - c.y, x.w - x.y, y.w - y.y, z.w - z.y);
}

} // namespace

// =============================================================================
// Câmera
// =============================================================================
Mat4 reverse_z_perspective(f32 fovY, f32 aspect, f32 nearZ) noexcept {
    const f32 f = 1.0f / std::tan(fovY * 0.5f);
    Mat4 m;
    m.col[0] = Vec4{f / std::max(aspect, 1e-6f), 0, 0, 0};
    m.col[1] = Vec4{0, f, 0, 0};
    m.col[2] = Vec4{0, 0, 0, 1};
    m.col[3] = Vec4{0, 0, nearZ, 0};
    return m;
}

Mat4 reverse_z_orthographic(f32 height, f32 aspect, f32 nearZ) noexcept {
    const f32 h = std::max(height, 1e-3f);
    const f32 span = std::max(kOrthoFarZ - nearZ, 1.0f);
    Mat4 m;
    m.col[0] = Vec4{2.0f / (h * std::max(aspect, 1e-6f)), 0, 0, 0};
    m.col[1] = Vec4{0, 2.0f / h, 0, 0};
    m.col[2] = Vec4{0, 0, -1.0f / span, 0};
    m.col[3] = Vec4{0, 0, kOrthoFarZ / span, 1};
    return m;
}

Mat4 camera_projection(const SceneCamera& c, f32 aspect) noexcept {
    if (c.orthographic && c.orthoHeight > 0.0f) return reverse_z_orthographic(c.orthoHeight, aspect, c.nearZ);
    return reverse_z_perspective(c.fovY, aspect, c.nearZ);
}

DofLens dof_lens(const SceneCamera& c, u32 imageHeight) noexcept {
    DofLens lens;
    if (c.orthographic) return lens;   // paralela: a lente fina não se aplica
    if (!c.dof || imageHeight == 0 || !(c.focusDistance > 0.0f) || !(c.fStop > 0.0f) || !(c.blurAmount > 0.0f)
        || !std::isfinite(c.focusDistance) || !std::isfinite(c.fStop) || !std::isfinite(c.blurAmount)) return lens;
    const f32 H = static_cast<f32>(imageHeight);
    // Focal equivalente do FOV vertical no sensor full frame (24 mm de altura).
    const f32 f = 0.5f * kCameraSensorHeightMm / std::tan(std::clamp(c.fovY, 1e-3f, 3.1f) * 0.5f);
    const f32 ppm = std::max(1e-3f, c.pixelsPerMeter);
    // Foco antes da focal não forma imagem real: o plano mais perto possível
    // fica logo depois dela.
    const f32 s1 = std::max(c.focusDistance / ppm * 1000.0f, f * 1.05f);
    const f32 diameterMm = f * f / (std::max(c.fStop, 0.1f) * (s1 - f));
    lens.cocScale = 0.5f * diameterMm / kCameraSensorHeightMm * H * c.blurAmount;
    lens.focusOverNear = (s1 / 1000.0f * ppm) / std::max(c.nearZ, 1e-3f);
    lens.maxRadius = std::min(0.02f * H * std::max(1.0f, c.blurAmount), 0.05f * H);
    if (!std::isfinite(lens.cocScale) || !std::isfinite(lens.focusOverNear)) return DofLens{};
    return lens;
}

RayTracingTier ray_tracing_tier(u32 mode) noexcept {
    RayTracingTier t;
    if (mode == 1) {        // Médio: o que cabe num celular de entrada com folga
        t = RayTracingTier{128, 12, 4, 6, 8, 12, 24, 12, 3, 6};
    } else if (mode >= 2) { // Alto
        t = RayTracingTier{256, 24, 6, 8, 12, 24, 32, 16, 4, 8};
    }
    return t;
}

SceneCamera default_camera(u32 compWidth, u32 compHeight) noexcept {
    SceneCamera c;
    const f32 h = static_cast<f32>(std::max(1u, compHeight));
    const f32 dist = h * 1.2f;
    c.fovY = 2.0f * std::atan(0.5f * h / dist);
    c.position = Vec3{static_cast<f32>(compWidth) * 0.5f, h * 0.5f, -dist};
    c.view = Mat4::translation(-c.position);
    c.nearZ = std::max(1.0f, dist * 0.01f);
    return c;
}

// =============================================================================
// GpuModel
// =============================================================================
Status GpuModel::upload(GPUBackend& gpu, const SceneAsset& asset) noexcept {
    // --- Geometria: três fluxos concatenados de todas as primitivas ------------
    usize vertexTotal = 0, indexTotal = 0;
    bool anySkin = false, fits16 = true;
    for (const Mesh& m : asset.meshes) {
        for (const Primitive& p : m.primitives) {
            vertexTotal += p.positions.size();
            indexTotal += p.indices.size();
            for (const auto& l : p.lods) indexTotal += l.size();
            anySkin = anySkin || p.skinned();
            fits16 = fits16 && p.positions.size() <= 65536;
        }
    }
    if (vertexTotal == 0 || indexTotal == 0) return Status{Errc::InvalidArgument, "modelo sem geometria"};
    indexType = fits16 ? IndexType::U16 : IndexType::U32;

    std::vector<Vec3> pos;
    std::vector<ShadingVertex> shade;
    std::vector<SkinVertex> skinV;
    std::vector<u16> idx16;
    std::vector<u32> idx32;
    pos.reserve(vertexTotal);
    shade.reserve(vertexTotal);
    if (anySkin) skinV.reserve(vertexTotal);
    if (fits16) idx16.reserve(indexTotal); else idx32.reserve(indexTotal);

    meshes.resize(asset.meshes.size());
    for (usize mi = 0; mi < asset.meshes.size(); ++mi) {
        for (const Primitive& p : asset.meshes[mi].primitives) {
            GpuPrimitive g;
            g.firstIndex = static_cast<u32>(fits16 ? idx16.size() : idx32.size());
            g.indexCount = static_cast<u32>(p.indices.size());
            g.vertexOffset = static_cast<i32>(pos.size());
            g.vertexCount = p.vertex_count();
            g.material = p.material;
            g.skinned = p.skinned();
            g.bounds = p.bounds;
            const usize n = p.positions.size();
            for (usize v = 0; v < n; ++v) {
                pos.push_back(p.positions[v]);
                ShadingVertex s{};
                const Vec3 nn = v < p.normals.size() ? p.normals[v] : Vec3{0, 0, 1};
                s.normal[0] = nn.x; s.normal[1] = nn.y; s.normal[2] = nn.z;
                const Vec4 t = v < p.tangents.size() ? p.tangents[v] : Vec4{1, 0, 0, 1};
                s.tangent[0] = t.x; s.tangent[1] = t.y; s.tangent[2] = t.z; s.tangent[3] = t.w;
                const Vec2 a = v < p.uv0.size() ? p.uv0[v] : Vec2{0, 0};
                const Vec2 b = v < p.uv1.size() ? p.uv1[v] : a;
                s.uv0[0] = a.x; s.uv0[1] = a.y;
                s.uv1[0] = b.x; s.uv1[1] = b.y;
                s.color = v < p.colors.size() ? p.colors[v] : 0xFFFFFFFFu;
                shade.push_back(s);
                if (anySkin) {
                    SkinVertex k{};
                    if (p.skinned()) {
                        for (int c = 0; c < 4; ++c) k.joints[c] = p.joints[v * 4 + c];
                        const Vec4 w = p.weights[v];
                        const f32 ws[4] = {w.x, w.y, w.z, w.w};
                        for (int c = 0; c < 4; ++c) k.weights[c] = static_cast<u16>(std::lround(std::clamp(ws[c], 0.0f, 1.0f) * 65535.0f));
                    } else {
                        k.weights[0] = 65535;
                    }
                    skinV.push_back(k);
                }
            }
            for (u32 i : p.indices) {
                if (fits16) idx16.push_back(static_cast<u16>(i)); else idx32.push_back(i);
            }
            g.lodFirst[0] = g.firstIndex;
            g.lodCount[0] = g.indexCount;
            for (const auto& lod : p.lods) {
                if (g.lodLevels >= GpuPrimitive::kMaxLods) break;
                g.lodFirst[g.lodLevels] = static_cast<u32>(fits16 ? idx16.size() : idx32.size());
                g.lodCount[g.lodLevels] = static_cast<u32>(lod.size());
                for (u32 i : lod) {
                    if (fits16) idx16.push_back(static_cast<u16>(i)); else idx32.push_back(i);
                }
                ++g.lodLevels;
            }
            meshes[mi].push_back(g);
        }
    }

    drawableNodes.clear();
    morphNodes.clear();
    for (usize n = 0; n < asset.nodes.size(); ++n) {
        const Node& node = asset.nodes[n];
        if (!node.inScene || node.mesh < 0 || static_cast<usize>(node.mesh) >= meshes.size()
            || meshes[node.mesh].empty()) continue;
        drawableNodes.push_back(static_cast<u32>(n));
        const auto& primitives = asset.meshes[node.mesh].primitives;
        if (std::any_of(primitives.begin(), primitives.end(), [](const Primitive& p) { return !p.morphTargets.empty(); }))
            morphNodes.push_back(static_cast<u32>(n));
    }

    auto make = [&](usize bytes, BufferUsage usage, const void* data, const char* name, BufferHandle& out) -> Status {
        BufferDesc d;
        d.bytes = bytes;
        d.usage = usage | BufferUsage::TransferDst;
        d.access = MemoryAccess::GpuOnly;
        d.debugName = name;
        auto b = gpu.create_buffer(d);
        if (!b.ok()) return b.status();
        out = *b;
        geometryBytes += bytes;
        return gpu.write_buffer(out, 0, data, bytes);
    };
    if (Status s = make(pos.size() * sizeof(Vec3), BufferUsage::Vertex, pos.data(), "3d-posicoes", positions); !s.ok()) return s;
    if (Status s = make(shade.size() * sizeof(ShadingVertex), BufferUsage::Vertex, shade.data(), "3d-shading", shading); !s.ok()) return s;
    if (anySkin) {
        if (Status s = make(skinV.size() * sizeof(SkinVertex), BufferUsage::Vertex, skinV.data(), "3d-skin", skin); !s.ok()) return s;
    }
    if (fits16) {
        if (Status s = make(idx16.size() * 2, BufferUsage::Index, idx16.data(), "3d-indices", indices); !s.ok()) return s;
    } else {
        if (Status s = make(idx32.size() * 4, BufferUsage::Index, idx32.data(), "3d-indices", indices); !s.ok()) return s;
    }

    // --- Texturas: uma por (imagem, espaço de cor, mipmaps) -----------------
    Errc resourceFailure = Errc::Ok;
    std::unordered_map<u64, TextureHandle> byImage;
    const auto authored_sampler = [&](const TextureRef& ref) {
        return ref.sampler >= 0 && ref.sampler < static_cast<i32>(asset.samplers.size())
            ? asset.samplers[ref.sampler] : Sampler{};
    };
    auto texture_for = [&](const TextureRef& ref, bool srgb) -> TextureHandle {
        if (!ref.valid() || ref.image >= static_cast<i32>(asset.images.size())) return {};
        const Image& img = asset.images[ref.image];
        const auto& pixels = img.pixels();
        if (pixels.empty() || img.width == 0) return {};
        const bool mipmaps = authored_sampler(ref).mipmaps;
        const u64 key = (static_cast<u64>(ref.image) << 2) | (srgb ? 2u : 0u) | (mipmaps ? 1u : 0u);
        if (auto it = byImage.find(key); it != byImage.end()) return it->second;
        TextureDesc d;
        d.width = img.width;
        d.height = img.height;
        d.mipLevels = mipmaps ? mip_count(img.width, img.height) : 1u;
        d.format = srgb ? SurfaceFormat::RGBA8_sRGB : SurfaceFormat::RGBA8;
        d.sampled = true;
        d.transferDst = true;
        d.debugName = srgb ? "3d-textura-cor" : "3d-textura-dado";
        auto t = gpu.create_texture(d);
        if (!t.ok()) { resourceFailure = t.code(); return {}; }
        const Status uploaded = gpu.upload_texture_level(*t, 0, 0, pixels.data(), pixels.size());
        if (!uploaded.ok()) {
            resourceFailure = uploaded.code();
            gpu.destroy_texture(*t);
            return {};
        }
        const Status mipStatus = d.mipLevels > 1 ? gpu.generate_mipmaps(*t) : OkStatus;
        if (!mipStatus.ok()) {
            gpu.destroy_texture(*t);
            if (mipStatus.code() != Errc::NotSupported) {
                resourceFailure = mipStatus.code();
                return {};
            }
            // Do not expose undefined mip levels to the sampler, including
            // alpha-tested materials at a distance.
            d.mipLevels = 1;
            t = gpu.create_texture(d);
            if (!t.ok()) { resourceFailure = t.code(); return {}; }
            const Status base = gpu.upload_texture_level(*t, 0, 0, pixels.data(), pixels.size());
            if (!base.ok()) { resourceFailure = base.code(); gpu.destroy_texture(*t); return {}; }
        }
        ownedTextures_.push_back(*t);
        textureBytes += d.estimated_bytes();
        byImage.emplace(key, *t);
        return *t;
    };
    const f32 aniso = std::min(8.0f, gpu.capabilities().maxSamplerAnisotropy);
    std::unordered_map<i32, SamplerHandle> bySampler;
    auto sampler_for = [&](const TextureRef& ref) -> SamplerHandle {
        if (auto it = bySampler.find(ref.sampler); it != bySampler.end()) return it->second;
        const Sampler s = authored_sampler(ref);
        SamplerDesc d;
        d.magFilter = s.mag == Filter::Nearest ? SamplerDesc::Filter::Nearest : SamplerDesc::Filter::Linear;
        d.minFilter = s.min == Filter::Nearest ? SamplerDesc::Filter::Nearest : SamplerDesc::Filter::Linear;
        d.mipmap = SamplerDesc::Mipmap::Linear;
        d.wrapU = to_desc(s.wrapS);
        d.wrapV = to_desc(s.wrapT);
        d.maxAnisotropy = s.mipmaps && s.min == Filter::Linear ? aniso : 1.0f;
        auto h = gpu.create_sampler(d);
        if (!h.ok()) resourceFailure = h.code();
        const SamplerHandle out = h.ok() ? *h : SamplerHandle{};
        if (h.ok()) ownedSamplers_.push_back(out);
        bySampler.emplace(ref.sampler, out);
        return out;
    };

    materials.resize(asset.materials.size());
    for (usize i = 0; i < asset.materials.size(); ++i) {
        const Material& m = asset.materials[i];
        GpuMaterial& g = materials[i];
        g.factors = m;
        const TextureRef* refs[5] = {&m.baseColorTex, &m.metallicRoughnessTex, &m.normalTex, &m.occlusionTex, &m.emissiveTex};
        const bool srgb[5] = {true, false, false, false, true};
        for (int k = 0; k < 5; ++k) {
            g.tex[k] = texture_for(*refs[k], srgb[k]);
            if (g.tex[k].valid()) g.samp[k] = sampler_for(*refs[k]);
        }
    }
    // Material padrão do glTF: branco, metal 1, rugosidade 1 — como o spec manda
    // para primitivas sem material.
    defaultMaterial.factors = Material{};
    if (resourceFailure != Errc::Ok) return Status{resourceFailure, "recurso do modelo 3D nao subiu para GPU"};
    return OkStatus;
}

void GpuModel::release(GPUBackend& gpu) noexcept {
    for (BufferHandle* b : {&positions, &shading, &skin, &indices}) {
        if (b->valid()) gpu.destroy_buffer(*b);
        *b = BufferHandle{};
    }
    for (TextureHandle t : ownedTextures_) gpu.destroy_texture(t);
    for (SamplerHandle s : ownedSamplers_) gpu.destroy_sampler(s);
    ownedTextures_.clear();
    ownedSamplers_.clear();
    meshes.clear();
    drawableNodes.clear();
    morphNodes.clear();
    materials.clear();
}

// Chão do grupo 3D (reflexo planar, sombra de contato, plano): ver Ground.cpp.
#include "Ground.cpp"

// =============================================================================
// SceneRenderer
// =============================================================================
Status SceneRenderer::initialize(GPUBackend& gpu, ShaderLibrary& shaders) noexcept {
    gpu_ = &gpu;
    shaders_ = &shaders;
    auto solid = [&](u8 r, u8 g, u8 b, u8 a, SurfaceFormat fmt, const char* name) -> TextureHandle {
        TextureDesc d;
        d.width = d.height = 1;
        d.format = fmt;
        d.sampled = true;
        d.transferDst = true;
        d.debugName = name;
        auto t = gpu.create_texture(d);
        if (!t.ok()) return {};
        const u8 px[4] = {r, g, b, a};
        (void)gpu.upload_texture_level(*t, 0, 0, px, 4);
        return *t;
    };
    white_ = solid(255, 255, 255, 255, SurfaceFormat::RGBA8, "3d-branco");
    flatNormal_ = solid(128, 128, 255, 255, SurfaceFormat::RGBA8, "3d-normal-plana");
    black_ = solid(0, 0, 0, 255, SurfaceFormat::RGBA8, "3d-preto");
    brdfLut_ = solid(255, 0, 0, 255, SurfaceFormat::RGBA8, "3d-brdf-padrao");
    {
        TextureDesc d;
        d.width = d.height = 1;
        d.cube = true;
        d.layers = 6;
        d.format = SurfaceFormat::RGBA8;
        d.sampled = true;
        d.transferDst = true;
        d.debugName = "3d-ambiente-padrao";
        auto t = gpu.create_texture(d);
        if (t.ok()) {
            envCube_ = *t;
            const u8 px[4] = {0, 0, 0, 255};
            for (u32 f = 0; f < 6; ++f) (void)gpu.upload_texture_level(envCube_, 0, f, px, 4);
        }
    }
    SamplerDesc sd;
    sd.mipmap = SamplerDesc::Mipmap::Linear;
    auto cs = gpu.create_sampler(sd);
    if (cs.ok()) cubeSampler_ = *cs;
    {
        SamplerDesc swap;
        swap.mipmap = SamplerDesc::Mipmap::Linear;
        swap.wrapU = swap.wrapV = SamplerDesc::Wrap::Repeat;
        swap.maxAnisotropy = std::min(8.0f, gpu.capabilities().maxSamplerAnisotropy);
        auto ss = gpu.create_sampler(swap);
        if (ss.ok()) swapSampler_ = *ss;
    }
    if (!white_.valid() || !flatNormal_.valid() || !envCube_.valid() || !cubeSampler_.valid()) {
        return Status{Errc::OutOfDeviceMemory, "texturas padrao do 3D"};
    }
    return OkStatus;
}

void SceneRenderer::release_environment() noexcept {
    // A finished job from the previous project must never repopulate this cache.
    if (pendingEnv_.valid()) { pendingEnv_.wait(); pendingEnv_ = {}; }
    if (pendingObjectEnv_.valid()) { pendingObjectEnv_.wait(); pendingObjectEnv_ = {}; }
    pendingObjectKey_ = ~0ull;
    pendingObjectSpecTier_ = 0;
    if (!gpu_) return;
    for (auto& env : sceneEnvironments_) {
        for (TextureHandle t : {env.irradiance, env.prefiltered, env.brdf, env.background})
            if (t.valid()) gpu_->destroy_texture(t);
    }
    sceneEnvironments_.clear();
    for (auto& kv : envSets_) {
        for (TextureHandle* t : {&kv.second.irradiance, &kv.second.prefiltered, &kv.second.brdf}) {
            if (t->valid()) gpu_->destroy_texture(*t);
        }
    }
    envSets_.clear();
    for (TextureHandle* t : {&irradiance_, &prefiltered_, &iblLut_, &background_}) {
        if (t->valid()) gpu_->destroy_texture(*t);
        *t = TextureHandle{};
    }
    // As texturas foram embora, então o que o renderer ACHA que está na GPU
    // também tem de ser esquecido — senão `request_environment` compara a
    // chave nova com uma antiga ainda "montada", não gera nada, e a cena fica
    // sem ambiente nenhum. The 1x1 black `envCube_` is a renderer-owned
    // typed fallback, not project HDR data. Keep it until shutdown: the
    // first asynchronous frame still binds samplerCube at PBR slots 5/6.
    envKey_ = pendingKey_ = ~0ull;
    envSpecTier_ = envBgTier_ = pendingSpecTier_ = pendingBgTier_ = 0;
    environmentBytes_ = 0;
    prefilteredSize_ = backgroundSize_ = 0;
    envRequested_ = false;
}

Status SceneRenderer::upload_environment(const EnvironmentMaps& maps, EnvSet& out) noexcept {
    if (!gpu_) return Errc::InvalidState;
    auto cube = [&](const CubeData& c, const char* name, TextureHandle& out) -> Status {
        TextureDesc d;
        d.width = d.height = c.size;
        d.cube = true;
        d.layers = 6;
        d.mipLevels = c.mips;
        d.format = SurfaceFormat::RGBA16F;
        d.sampled = true;
        d.transferDst = true;
        d.debugName = name;
        auto t = gpu_->create_texture(d);
        if (!t.ok()) return t.status();
        for (u32 m = 0; m < c.mips; ++m) {
            const u32 s = std::max(1u, c.size >> m);
            const usize faceHalfs = static_cast<usize>(s) * s * 4;
            for (u32 f = 0; f < 6; ++f) {
                const Status st = gpu_->upload_texture_level(*t, m, f, c.levels[m].data() + faceHalfs * f, faceHalfs * 2);
                if (!st.ok()) {
                    gpu_->destroy_texture(*t);
                    return st;
                }
            }
        }
        out = *t;
        return OkStatus;
    };
    TextureHandle irr{}, pre{}, lut{};
    if (Status s = cube(maps.irradiance, "3d-irradiancia", irr); !s.ok()) return s;
    if (Status s = cube(maps.prefiltered, "3d-especular", pre); !s.ok()) {
        gpu_->destroy_texture(irr);
        return s;
    }
    TextureDesc ld;
    ld.width = ld.height = maps.lutSize;
    ld.format = SurfaceFormat::RGBA16F;
    ld.sampled = true;
    ld.transferDst = true;
    ld.debugName = "3d-brdf";
    auto l = gpu_->create_texture(ld);
    if (!l.ok() || !gpu_->upload_texture_level(*l, 0, 0, maps.brdfLut.data(), maps.brdfLut.size() * 2).ok()) {
        if (l.ok()) gpu_->destroy_texture(*l);
        gpu_->destroy_texture(irr);
        gpu_->destroy_texture(pre);
        return Status{Errc::OutOfDeviceMemory, "LUT da BRDF"};
    }
    lut = *l;
    out.irradiance = irr;
    out.prefiltered = pre;
    out.brdf = lut;
    out.mips = maps.prefiltered.mips;
    out.bytes = maps.brdfLut.size() * sizeof(u16);
    for (const auto* cube : {&maps.irradiance, &maps.prefiltered})
        for (const auto& level : cube->levels) out.bytes += level.size() * sizeof(u16);
    return OkStatus;
}

Status SceneRenderer::set_environment(const EnvironmentMaps& maps) noexcept {
    EnvSet novo;
    const Status s = upload_environment(maps, novo);
    if (!s.ok()) return s;
    // Troca SÓ os mapas do grupo. Não é `release_environment()`: ela esquece
    // também a chave e o pedido pendente (e os ambientes por objeto) — com a
    // chave zerada, quem chamou gravava `envKey_ = pendingKey_ = ~0`, o
    // próximo quadro não reconhecia o ambiente que acabou de subir e pedia
    // outro: o IBL era refeito em laço durante o preview (texto/modelo 3D
    // piscando entre a luz do HDRI e a do estúdio, e CPU esquentando).
    if (irradiance_.valid()) sceneEnvironments_.push_back(current_environment());
    irradiance_ = prefiltered_ = iblLut_ = background_ = TextureHandle{};
    environmentBytes_ = novo.bytes;
    // Fundo com a cadeia de mips inteira: o céu escolhe o LOD pela pegada do
    // pixel (nítido sem serrilhar) e o desfoque sobe nela.
    backgroundSize_ = 0;
    const CubeData& b = maps.background;
    if (b.size > 0 && b.mips > 0 && b.levels.size() >= b.mips) {
        TextureDesc bg;
        bg.width = bg.height = b.size; bg.layers = 6; bg.cube = true; bg.mipLevels = b.mips;
        bg.format = SurfaceFormat::RGBA16F; bg.sampled = true; bg.transferDst = true; bg.debugName = "3d-fundo";
        auto texture = gpu_->create_texture(bg);
        if (texture.ok()) {
            bool uploaded = true;
            for (u32 m = 0; m < b.mips && uploaded; ++m) {
                const u32 side = std::max(1u, b.size >> m);
                const usize count = static_cast<usize>(side) * side * 4;
                for (u32 f = 0; f < 6 && uploaded; ++f)
                    uploaded = gpu_->upload_texture_level(*texture, m, f, b.levels[m].data() + count * f, count * 2).ok();
            }
            if (uploaded) {
                background_ = *texture; backgroundSize_ = b.size;
                for (const auto& level : b.levels) environmentBytes_ += level.size() * sizeof(u16);
            } else gpu_->destroy_texture(*texture);
        }
    }
    ++envUploads_;
    irradiance_ = novo.irradiance;
    prefiltered_ = novo.prefiltered;
    iblLut_ = novo.brdf;
    prefilteredMips_ = novo.mips;
    prefilteredSize_ = maps.prefiltered.size;
    return OkStatus;
}

SceneRenderer::CachedSceneEnvironment SceneRenderer::current_environment() const noexcept {
    return {envKey_, envLastFrame_, irradiance_, prefiltered_, iblLut_, background_,
            prefilteredMips_, prefilteredSize_, backgroundSize_, envSpecTier_, envBgTier_, environmentBytes_};
}

void SceneRenderer::use_environment(const CachedSceneEnvironment& e) noexcept {
    envKey_ = e.key; envLastFrame_ = e.lastFrame;
    irradiance_ = e.irradiance; prefiltered_ = e.prefiltered; iblLut_ = e.brdf; background_ = e.background;
    prefilteredMips_ = e.mips; prefilteredSize_ = e.specularSize; backgroundSize_ = e.backgroundSize;
    envSpecTier_ = e.specularTier; envBgTier_ = e.backgroundTier;
    environmentBytes_ = e.bytes;
}

bool SceneRenderer::restore_environment(u64 key) noexcept {
    auto best = sceneEnvironments_.end();
    u64 quality = key == envKey_ ? (static_cast<u64>(envSpecTier_) << 32) | envBgTier_ : 0;
    for (auto it = sceneEnvironments_.begin(); it != sceneEnvironments_.end(); ++it) {
        const u64 tier = (static_cast<u64>(it->specularTier) << 32) | it->backgroundTier;
        if (it->key == key && tier > quality) { best = it; quality = tier; }
    }
    if (best != sceneEnvironments_.end()) {
        const auto previous = current_environment();
        use_environment(*best); *best = previous;
    }
    return key == envKey_;
}

void SceneRenderer::trim_scene_environments(u64 frameNumber) noexcept {
    // Keep four recently used environments. More may coexist in a complex
    // frame, but never evict a texture captured by an unsubmitted pass.
    constexpr u64 cacheBudget = 64ull * 1024 * 1024;
    u64 cachedBytes = 0;
    for (const auto& e : sceneEnvironments_) cachedBytes += e.bytes;
    for (const auto& e : envSets_) cachedBytes += e.second.bytes;
    while (sceneEnvironments_.size() > kMaxEnvSets || cachedBytes > cacheBudget) {
        auto oldest = sceneEnvironments_.end();
        for (auto it = sceneEnvironments_.begin(); it != sceneEnvironments_.end(); ++it)
            if (frameNumber > it->lastFrame && frameNumber - it->lastFrame > 2
                && (oldest == sceneEnvironments_.end() || it->lastFrame < oldest->lastFrame)) oldest = it;
        if (oldest == sceneEnvironments_.end()) break;
        for (TextureHandle t : {oldest->irradiance, oldest->prefiltered, oldest->brdf, oldest->background})
            if (t.valid()) gpu_->destroy_texture(t);
        cachedBytes -= oldest->bytes;
        sceneEnvironments_.erase(oldest);
    }
    while (envSets_.size() > kMaxEnvSets || cachedBytes > cacheBudget) {
        auto oldest = envSets_.end();
        for (auto it = envSets_.begin(); it != envSets_.end(); ++it)
            if (frameNumber > it->second.lastFrame && frameNumber - it->second.lastFrame > 2
                && (oldest == envSets_.end() || it->second.lastFrame < oldest->second.lastFrame)) oldest = it;
        if (oldest == envSets_.end()) break;
        for (TextureHandle t : {oldest->second.irradiance, oldest->second.prefiltered, oldest->second.brdf})
            if (t.valid()) gpu_->destroy_texture(t);
        cachedBytes -= oldest->second.bytes;
        envSets_.erase(oldest);
    }
}

namespace {
/// A chave do ambiente na GPU: o HDRI (0 = estúdio neutro do projeto).
u64 key_of(const SceneEnvironment& env) noexcept { return env.hdri ? env.hdriKey : 0ull; }
} // namespace

void SceneRenderer::poll_object_environment(u64 frameNumber, bool wait) noexcept {
    if (!pendingObjectEnv_.valid()
        || (!wait && pendingObjectEnv_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) return;
    const u64 key = pendingObjectKey_;
    const u32 tier = pendingObjectSpecTier_;
    pendingObjectKey_ = ~0ull;
    pendingObjectSpecTier_ = 0;
    // Upload only on the render thread. Keep older maps alive because earlier
    // groups/subframes may already have captured their handles this frame.
    EnvironmentMaps maps;
    EnvSet next;
    const u64 started = environmentTrace_ ? monotonic_ns() : 0;
    const bool completed = take_environment_job(pendingObjectEnv_, maps);
    const u64 waited = environmentTrace_ ? monotonic_ns() : 0;
    const bool uploaded = completed && gpu_ && upload_environment(maps, next).ok();
    if (environmentTrace_) AUREA_LOG_INFO("capture-environment object-future key=%llu spec=%u future_wait_ms=%.3f upload_ms=%.3f ok=%u",
        static_cast<unsigned long long>(key), tier, static_cast<double>(waited - started) * 1e-6,
        static_cast<double>(monotonic_ns() - waited) * 1e-6, uploaded ? 1u : 0u);
    if (!uploaded) {
        mark_incomplete(__FILE__, __LINE__);
        return;
    }
    next.specularTier = tier;
    next.lastFrame = frameNumber;
    envSets_.emplace_back(key, next);
    trim_scene_environments(frameNumber);
}

const SceneRenderer::EnvSet* SceneRenderer::environment_set(const SceneEnvironment& env, u64 frameNumber, bool wait) noexcept {
    if (!gpu_) return nullptr;
    poll_object_environment(frameNumber, wait);
    const u64 key = key_of(env);
    EnvironmentQuality q = wait ? envFinal_ : envPreview_;
    // ULTRA may request final-size maps in preview, but must still leave CPU
    // cores for video decode and interaction. Worker count never changes pixels.
    if (!wait) q.threads = q.threads ? std::min(q.threads, 2u) : 2u;
    q.backgroundSize = 0;
    EnvSet* best = nullptr;
    for (auto& kv : envSets_) {
        if (kv.first == key && (!best || kv.second.specularTier > best->specularTier)) best = &kv.second;
    }
    if (best) {
        best->lastFrame = frameNumber;
        if (best->specularTier >= q.specularSize) return best;
        q.specularSize = std::max(q.specularSize, best->specularTier);
    }
    if (wait) {
        EnvSet next;
        const u64 started = environmentTrace_ ? monotonic_ns() : 0;
        EnvironmentMaps maps;
        const bool generated = build_environment_now(env.hdri, q, maps);
        const u64 built = environmentTrace_ ? monotonic_ns() : 0;
        const Status uploaded = generated ? upload_environment(maps, next) : Status{Errc::OutOfMemory, "ambiente do objeto"};
        if (environmentTrace_) AUREA_LOG_INFO("capture-environment object key=%llu spec=%u background=%u cpu_build_ms=%.3f upload_ms=%.3f result=%d",
            static_cast<unsigned long long>(key), q.specularSize, q.backgroundSize,
            static_cast<double>(built - started) * 1e-6, static_cast<double>(monotonic_ns() - built) * 1e-6, uploaded.raw());
        if (!uploaded.ok()) { mark_incomplete(__FILE__, __LINE__); return nullptr; }
        next.specularTier = q.specularSize;
        next.lastFrame = frameNumber;
        envSets_.emplace_back(key, next);
        trim_scene_environments(frameNumber);
        // The new entry was just touched, so trimming cannot remove it.
        return &envSets_.back().second;
    }
    // One object job in flight for all groups. Its future is never replaced
    // while busy, so a cold HDRI cannot block the render thread or fan out
    // into a thread per model. The next requested HDRI starts on a later frame.
    if (!pendingObjectEnv_.valid() && start_environment_job(pendingObjectEnv_, env.hdri, q)) {
        pendingObjectKey_ = key;
        pendingObjectSpecTier_ = q.specularSize;
    }
    mark_incomplete(__FILE__, __LINE__);
    return best;
}

void SceneRenderer::request_environment(const SceneEnvironment& env, bool needed) noexcept {
    if (!gpu_) return;
    // Drain a finished object job even if its object was removed while it ran.
    poll_object_environment(statsFrame_ == ~0ull ? 0 : statsFrame_, false);
    const u64 key = key_of(env);
    if (pendingEnv_.valid() && pendingEnv_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        EnvironmentMaps maps;
        const Status s = take_environment_job(pendingEnv_, maps) ? set_environment(maps)
                                                                 : Status{Errc::OutOfMemory, "ambiente da cena"};
        if (!s.ok()) {
            if (needed) mark_incomplete(__FILE__, __LINE__);
            AUREA_LOG_WARN("3D: ambiente nao subiu: %s", s.message().data());
        }
        else { envKey_ = pendingKey_; envSpecTier_ = pendingSpecTier_; envBgTier_ = pendingBgTier_; }
    }
    if (!needed) return;
    // Atendido: mesma chave, qualidade ≥ a do preview e fundo (se pedido).
    // O que está na GPU nunca é rebaixado (um final do export serve ao preview).
    const u32 wantBg = env.showBackground ? envPreview_.backgroundSize : 0u;
    restore_environment(key);
    const bool same = key == envKey_;
    if (same) envLastFrame_ = statsFrame_ == ~0ull ? 0 : statsFrame_;
    if (same && envSpecTier_ >= envPreview_.specularSize && envBgTier_ >= wantBg
        && (wantBg == 0 || background_.valid())) return;
    if (pendingEnv_.valid()) { mark_incomplete(__FILE__, __LINE__); return; }
    EnvironmentQuality q = envPreview_;
    q.threads = q.threads ? std::min(q.threads, 2u) : 2u;
    q.specularSize = same ? std::max(envSpecTier_, q.specularSize) : q.specularSize;
    q.backgroundSize = same ? std::max(envBgTier_, wantBg) : wantBg;
    if (start_environment_job(pendingEnv_, env.hdri, q)) {
        envRequested_ = true;
        pendingKey_ = key;
        pendingSpecTier_ = q.specularSize;
        pendingBgTier_ = q.backgroundSize;
    }
    mark_incomplete(__FILE__, __LINE__);
}

Status SceneRenderer::prepare_environment(const SceneEnvironment& env, u64 frameNumber, bool object) noexcept {
    if (!gpu_) return Errc::InvalidState;
    const u64 key = key_of(env);
    auto& pending = object ? pendingObjectEnv_ : pendingEnv_;
    const u32 wantBg = !object && env.showBackground ? envFinal_.backgroundSize : 0u;
    if (pending.valid()) {
        // Replacing a live std::async future can block in its destructor.
        // Drain an obsolete preview job only after it has actually finished.
        if (pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return Errc::Busy;
        const u64 pendingKey = object ? pendingObjectKey_ : pendingKey_;
        const u32 pendingSpec = object ? pendingObjectSpecTier_ : pendingSpecTier_;
        const u32 pendingBg = object ? 0u : pendingBgTier_;
        EnvironmentMaps maps;
        if (!take_environment_job(pending, maps)) return Errc::OutOfMemory;
        if (pendingKey == key && pendingSpec >= envFinal_.specularSize && pendingBg >= wantBg) {
            const u64 started = environmentTrace_ ? monotonic_ns() : 0;
            Status status;
            if (object) {
                EnvSet next;
                status = upload_environment(maps, next);
                if (status.ok()) {
                    next.specularTier = pendingSpec; next.lastFrame = frameNumber;
                    envSets_.emplace_back(key, next);
                }
            } else {
                status = set_environment(maps);
                if (status.ok()) {
                    envKey_ = key; envSpecTier_ = pendingSpec; envBgTier_ = pendingBg;
                    envLastFrame_ = frameNumber; envRequested_ = true;
                }
            }
            if (environmentTrace_) AUREA_LOG_INFO("capture-resource environment-ready key=%llu object=%u spec=%u background=%u upload_ms=%.3f result=%d",
                static_cast<unsigned long long>(key), object ? 1u : 0u, pendingSpec, pendingBg,
                static_cast<double>(monotonic_ns() - started) * 1e-6, status.raw());
            if (!status.ok()) return status;
        }
    }
    EnvironmentQuality quality = envFinal_;
    quality.backgroundSize = wantBg;
    if (object) {
        for (auto& entry : envSets_) if (entry.first == key) {
            entry.second.lastFrame = frameNumber;
            if (entry.second.specularTier >= quality.specularSize) return OkStatus;
            quality.specularSize = std::max(quality.specularSize, entry.second.specularTier);
        }
    } else {
        restore_environment(key);
        if (key == envKey_) {
            envLastFrame_ = frameNumber;
            if (envSpecTier_ >= quality.specularSize && envBgTier_ >= wantBg
                && (wantBg == 0 || background_.valid())) return OkStatus;
            quality.specularSize = std::max(quality.specularSize, envSpecTier_);
            quality.backgroundSize = std::max(quality.backgroundSize, envBgTier_);
        }
    }
    if (!start_environment_job(pending, env.hdri, quality, environmentPrepareProbe_, environmentPrepareProbeContext_)) return Errc::OutOfMemory;
    if (object) { pendingObjectKey_ = key; pendingObjectSpecTier_ = quality.specularSize; }
    else { pendingKey_ = key; pendingSpecTier_ = quality.specularSize; pendingBgTier_ = quality.backgroundSize; }
    if (environmentTrace_) AUREA_LOG_INFO("capture-resource environment-start key=%llu object=%u spec=%u background=%u",
        static_cast<unsigned long long>(key), object ? 1u : 0u, quality.specularSize, quality.backgroundSize);
    return Errc::Busy;
}

void SceneRenderer::finish_environment(const SceneEnvironment& env) noexcept {
    // Export/captura: o ambiente CERTO, na qualidade final, já no primeiro
    // quadro (sem esperar a troca). Um preview em andamento da mesma chave e
    // qualidade serve; se for menor, espera e gera o final.
    if (!gpu_) return;
    const u64 key = key_of(env);
    restore_environment(key);
    const u32 wantBg = env.showBackground ? envFinal_.backgroundSize : 0u;
    auto enough = [&](u64 k, u32 spec, u32 bg) { return k == key && spec >= envFinal_.specularSize && bg >= wantBg; };
    if (enough(envKey_, envSpecTier_, envBgTier_) && (wantBg == 0 || background_.valid()) && !pendingEnv_.valid()) return;
    const u64 started = environmentTrace_ ? monotonic_ns() : 0;
    const u32 previousSpec = envSpecTier_;
    u64 waited = started, built = started;
    bool generated = false;
    EnvironmentMaps maps;
    u32 spec = 0, backgroundTier = 0;
    if (pendingEnv_.valid() && enough(pendingKey_, pendingSpecTier_, pendingBgTier_)) {
        if (!take_environment_job(pendingEnv_, maps)) { mark_incomplete(__FILE__, __LINE__); return; }
        waited = built = environmentTrace_ ? monotonic_ns() : 0;
        spec = pendingSpecTier_;
        backgroundTier = pendingBgTier_;
    } else {
        if (pendingEnv_.valid()) pendingEnv_.wait();
        pendingEnv_ = {};
        waited = environmentTrace_ ? monotonic_ns() : 0;
        if (enough(envKey_, envSpecTier_, envBgTier_) && (wantBg == 0 || background_.valid())) return;
        EnvironmentQuality q = envFinal_;
        q.backgroundSize = key == envKey_ ? std::max(envBgTier_, wantBg) : wantBg;
        q.specularSize = key == envKey_ ? std::max(envSpecTier_, q.specularSize) : q.specularSize;
        if (!build_environment_now(env.hdri, q, maps)) { mark_incomplete(__FILE__, __LINE__); return; }
        generated = true;
        built = environmentTrace_ ? monotonic_ns() : 0;
        spec = q.specularSize;
        backgroundTier = q.backgroundSize;
    }
    envRequested_ = true;
    const Status s = set_environment(maps);
    if (environmentTrace_) AUREA_LOG_INFO("capture-environment scene key=%llu previous_spec=%u spec=%u background=%u generated=%u future_wait_ms=%.3f cpu_build_ms=%.3f upload_ms=%.3f result=%d",
        static_cast<unsigned long long>(key), previousSpec, spec, backgroundTier, generated ? 1u : 0u,
        static_cast<double>(waited - started) * 1e-6, static_cast<double>(built - waited) * 1e-6,
        static_cast<double>(monotonic_ns() - built) * 1e-6, s.raw());
    if (!s.ok()) {
        mark_incomplete(__FILE__, __LINE__);
        AUREA_LOG_WARN("3D: ambiente nao subiu: %s", s.message().data());
    }
    else { envKey_ = key; envSpecTier_ = spec; envBgTier_ = backgroundTier; }
}

std::shared_ptr<SceneRenderer::UploadPool> SceneRenderer::make_upload_pool(BufferUsage usage, usize minBytes, const char* name) {
    auto pool = std::make_shared<UploadPool>();
    pool->usage = usage;
    pool->minBytes = minBytes;
    pool->name = name;
    return pool;
}

namespace {
/// Um buffer emprestado a um build; volta ao pool quando a GPU termina o quadro.
struct UploadTicket {
    std::shared_ptr<SceneRenderer::UploadPool> pool;
    SceneRenderer::UploadPool::Buf buf;
    u32 generation = 0;
};
} // namespace

BufferHandle SceneRenderer::take_upload(const std::shared_ptr<UploadPool>& pool, usize bytes) noexcept {
    UploadPool::Buf buf{};
    BufferHandle retire{};
    {
        std::lock_guard<std::mutex> lock(pool->mutex);
        // O menor livre que cabe (em regime as capacidades ficam parecidas).
        usize pick = pool->free.size();
        for (usize i = 0; i < pool->free.size(); ++i) {
            if (pool->free[i].cap >= bytes && (pick == pool->free.size() || pool->free[i].cap < pool->free[pick].cap)) pick = i;
        }
        if (pick < pool->free.size()) {
            buf = pool->free[pick];
            pool->free[pick] = pool->free.back();
            pool->free.pop_back();
        } else if (!pool->free.empty()) {
            // Nenhum cabe: um pequeno sai, para o pool não acumular sobras.
            retire = pool->free.back().handle;
            pool->free.pop_back();
            pool->all.erase(std::remove_if(pool->all.begin(), pool->all.end(), [retire](const UploadPool::Buf& b) { return b.handle == retire; }), pool->all.end());
        }
    }
    if (retire.valid()) gpu_->destroy_buffer(retire);
    if (!buf.handle.valid()) {
        BufferDesc bd;
        // Exact demand avoids doubling the peak for large morph/instance uploads.
        bd.bytes = std::max<usize>(bytes, pool->minBytes);
        bd.usage = pool->usage;
        bd.access = MemoryAccess::Upload;
        bd.debugName = pool->name;
        auto b = gpu_->create_buffer(bd);
        if (!b.ok()) return BufferHandle{};
        buf = UploadPool::Buf{*b, bd.bytes};
        std::lock_guard<std::mutex> lock(pool->mutex);
        pool->all.push_back(buf);
    }
    u32 generation = 0;
    {
        std::lock_guard<std::mutex> lock(pool->mutex);
        generation = pool->generation;
    }
    // Sem memória para o bilhete o buffer só não volta à fila (o shutdown o
    // destrói pela lista `all`): nunca é reusado antes da GPU terminar.
    if (auto* ticket = new (std::nothrow) UploadTicket{pool, buf, generation}) {
        gpu_->defer_until_gpu_done([](void* p) {
            std::unique_ptr<UploadTicket> t(static_cast<UploadTicket*>(p));
            std::lock_guard<std::mutex> lock(t->pool->mutex);
            if (t->generation == t->pool->generation) t->pool->free.push_back(t->buf);
        }, ticket);
    }
    return buf.handle;
}

void SceneRenderer::drop_upload_pools(bool destroy) noexcept {
    for (const std::shared_ptr<UploadPool>& pool : {jointPool_, morphPool_, instPool_}) {
        std::lock_guard<std::mutex> lock(pool->mutex);
        if (destroy && gpu_) {
            for (const auto& b : pool->all) gpu_->destroy_buffer(b.handle);
        }
        pool->all.clear();
        pool->free.clear();
        ++pool->generation;
    }
}

u32 SceneRenderer::trim_upload_pools() noexcept {
    u32 released = 0;
    if (!gpu_) return released;
    for (const auto& pool : {jointPool_, morphPool_, instPool_}) {
        std::lock_guard<std::mutex> lock(pool->mutex);
        for (const auto& b : pool->free) {
            gpu_->destroy_buffer(b.handle);
            pool->all.erase(std::remove_if(pool->all.begin(), pool->all.end(), [&b](const UploadPool::Buf& held) { return held.handle == b.handle; }), pool->all.end());
            ++released;
        }
        pool->free.clear();
    }
    return released;
}

void SceneRenderer::shutdown() noexcept {
    if (pendingEnv_.valid()) pendingEnv_.wait();
    if (pendingObjectEnv_.valid()) pendingObjectEnv_.wait();
    environmentPrepareProbe_ = nullptr; environmentPrepareProbeContext_ = nullptr;
    environmentTrace_ = false;
    if (!gpu_) return;
    drop_upload_pools(true);
    release_all();
    release_environment();
    for (TextureHandle* t : {&white_, &flatNormal_, &black_, &envCube_, &brdfLut_}) {
        if (t->valid()) gpu_->destroy_texture(*t);
        *t = TextureHandle{};
    }
    if (cubeSampler_.valid()) gpu_->destroy_sampler(cubeSampler_);
    cubeSampler_ = SamplerHandle{};
    if (swapSampler_.valid()) gpu_->destroy_sampler(swapSampler_);
    swapSampler_ = SamplerHandle{};
    gpu_ = nullptr;
}

void SceneRenderer::forget_device() noexcept {
    models_.clear();
    drop_upload_pools(false);
    irradiance_ = prefiltered_ = iblLut_ = background_ = TextureHandle{};
    white_ = flatNormal_ = black_ = envCube_ = brdfLut_ = TextureHandle{};
    cubeSampler_ = SamplerHandle{};
    swapSampler_ = SamplerHandle{};
    sceneEnvironments_.clear();
    envSets_.clear();
    envKey_ = pendingKey_ = ~0ull;
    environmentBytes_ = 0;
    if (pendingEnv_.valid()) { pendingEnv_.wait(); pendingEnv_ = {}; }
    if (pendingObjectEnv_.valid()) { pendingObjectEnv_.wait(); pendingObjectEnv_ = {}; }
    pendingObjectKey_ = ~0ull;
    pendingObjectSpecTier_ = 0;
    environmentPrepareProbe_ = nullptr; environmentPrepareProbeContext_ = nullptr;
    environmentTrace_ = false;
    gpu_ = nullptr;
}

const GpuModel* SceneRenderer::model(u64 assetKey, const SceneAsset& asset) noexcept {
    Entry& e = models_[assetKey];
    if (e.model) return e.model.get();
    const u64 now = static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    // 0.5.2 (E1): o modelo que falhou de vez (`failed`) não volta nesta
    // sessão: "indisponível", não "incompleto". Antes todo quadro com ele
    // ficava incompleto para sempre e o export parava nele em todo degrau. A
    // espera curta depois de falta de memória (retryAfterNs) segue incompleta.
    if (e.failed || !gpu_) { mark_unavailable(__FILE__, __LINE__); return nullptr; }
    if (now < e.retryAfterNs) { mark_incomplete(__FILE__, __LINE__); return nullptr; }
    auto m = std::make_unique<GpuModel>();
    if (const Status s = m->upload(*gpu_, asset); !s.ok()) {
        AUREA_LOG_ERROR("3D: upload do modelo falhou: %s", s.message().data());
        m->release(*gpu_);
        // Resource pressure can clear after trimming/export. Permanent failure
        // would make the model disappear until the project was reopened.
        e.failed = s.code() != Errc::OutOfDeviceMemory && s.code() != Errc::OutOfMemory
            && s.code() != Errc::BudgetExceeded && s.code() != Errc::Timeout;
        e.retryAfterNs = now + 500'000'000ull;
        if (e.failed) mark_unavailable(__FILE__, __LINE__);
        else mark_incomplete(__FILE__, __LINE__);
        return nullptr;
    }
    AUREA_LOG_INFO("3D: modelo na GPU (%.1f MB geometria, %.1f MB texturas)", m->geometryBytes / 1048576.0,
                   m->textureBytes / 1048576.0);
    e.model = std::move(m);
    return e.model.get();
}

void SceneRenderer::collect(u64 frameNumber, u64 idleFrames) noexcept {
    if (gpu_) trim_scene_environments(frameNumber);
    for (auto it = models_.begin(); it != models_.end();) {
        if (frameNumber > it->second.lastFrame + idleFrames) {
            if (it->second.model && gpu_) it->second.model->release(*gpu_);
            it = models_.erase(it);
        } else {
            ++it;
        }
    }
}

u32 SceneRenderer::trim_environment_cache(u64 frameNumber) noexcept {
    if (!gpu_) return 0;
    u32 released = 0;
    const auto release = [&](std::initializer_list<TextureHandle> textures) {
        for (TextureHandle texture : textures) if (texture.valid()) {
            gpu_->destroy_texture(texture);
            ++released;
        }
    };
    for (auto it = sceneEnvironments_.begin(); it != sceneEnvironments_.end();) {
        if (it->lastFrame >= frameNumber) { ++it; continue; }
        release({it->irradiance, it->prefiltered, it->brdf, it->background});
        it = sceneEnvironments_.erase(it);
    }
    for (auto it = envSets_.begin(); it != envSets_.end();) {
        if (it->second.lastFrame >= frameNumber) { ++it; continue; }
        release({it->second.irradiance, it->second.prefiltered, it->second.brdf});
        it = envSets_.erase(it);
    }
    if (envLastFrame_ < frameNumber) {
        release({irradiance_, prefiltered_, iblLut_, background_});
        use_environment(CachedSceneEnvironment{});
        envRequested_ = false;
    }
    // Do not wait for a background HDR build in an OS pressure callback.
    // Its future owns CPU data only; request_environment consumes it safely.
    return released;
}

void SceneRenderer::release_models() noexcept {
    for (auto& [k, e] : models_) {
        if (e.model && gpu_) e.model->release(*gpu_);
    }
    models_.clear();
}

void SceneRenderer::release_all() noexcept {
    drop_upload_pools(true);
    release_models();
    // O AMBIENTE também é do projeto, não do aparelho. Este cache é indexado
    // pelo id do asset do HDRI (`key_of`), e dois projetos REAPROVEITAM os
    // mesmos ids: o slot 1 de um projeto não é o slot 1 do seguinte. Sem
    // soltar aqui, abrir um projeto novo continuava desenhando com o HDRI do
    // anterior — era o que o teste Gpu.HdriLightsTheModelAndSurvivesReopen
    // pegava (o verde ficava vermelho).
    release_environment();
}

u64 SceneRenderer::resident_bytes() const noexcept {
    u64 b = environmentBytes_;
    for (const auto& e : sceneEnvironments_) b += e.bytes;
    for (const auto& e : envSets_) b += e.second.bytes;
    for (const auto& [k, e] : models_) {
        if (e.model) b += e.model->geometryBytes + e.model->textureBytes;
    }
    for (const auto& pool : {jointPool_, morphPool_, instPool_}) {
        std::lock_guard<std::mutex> lock(pool->mutex);
        for (const auto& upload : pool->all) b += upload.cap;
    }
    return b;
}

PipelineKey SceneRenderer::shadow_key(bool skinned, bool cutout) const noexcept {
    const ShaderId vertex = cutout
        ? (skinned ? ShaderId::scene3d_shadow_cutout_skinned_vert : ShaderId::scene3d_shadow_cutout_vert)
        : (skinned ? ShaderId::scene3d_shadow_shadow_skinned_vert : ShaderId::scene3d_shadow_shadow_vert);
    const ShaderId fragment = cutout ? ShaderId::scene3d_shadow_cutout_frag : ShaderId::scene3d_shadow_shadow_frag;
    PipelineKey k = PipelineKey::graphics(vertex, fragment, SurfaceFormat::RGBA16F, false, BlendMode::Normal);
    k.mesh = cutout ? (skinned ? MeshLayout::Skinned : MeshLayout::Static)
                    : (skinned ? MeshLayout::SkinnedPosition : MeshLayout::PositionOnly);
    k.hasDepth = true;
    k.depthOnly = true;
    k.depthTest = true;
    k.depthWrite = true;
    k.depthCompare = CompareOp::LessOrEqual;   // mapa de sombra: Z comum, limpa em 1
    k.depthFormat = SurfaceFormat::Depth32F;
    k.cull = CullMode::None;                   // dupla face e malhas abertas projetam sombra
    k.depthBiasConstant = 1.25f;
    k.depthBiasSlope = 1.75f;
    return k;
}

// 0.4.6: a profundidade da oclusão ambiente — os vértices da sombra (só
// posição, skin e morph prontos), com a câmera da cena: Z reverso como o
// passe principal (limpa em 0), sem o viés da sombra.
PipelineKey SceneRenderer::ao_depth_key(bool skinned, bool cutout) const noexcept {
    PipelineKey k = shadow_key(skinned, cutout);
    k.depthCompare = CompareOp::GreaterOrEqual;
    k.depthBiasConstant = 0.0f;
    k.depthBiasSlope = 0.0f;
    return k;
}

// 0.4.6: o mesmo pré-passe com cor — os fatores do material para o SSR.
PipelineKey SceneRenderer::ssr_material_key(bool skinned, bool cutout) const noexcept {
    PipelineKey k = ao_depth_key(skinned, cutout);
    k.fragment = cutout ? ShaderId::scene3d_shadow_cutout_material_frag : ShaderId::scene3d_shadow_material_frag;
    k.format = SurfaceFormat::RGBA8;
    k.depthOnly = false;
    return k;
}

PipelineKey SceneRenderer::key_for(AlphaMode mode, bool doubleSided, bool skinned) const noexcept {
    PipelineKey k = PipelineKey::graphics(skinned ? ShaderId::scene3d_pbr_mesh_skinned_vert : ShaderId::scene3d_pbr_mesh_vert,
                                          ShaderId::scene3d_pbr_pbr_frag, SurfaceFormat::RGBA16F,
                                          mode == AlphaMode::Blend, BlendMode::Normal);
    k.mesh = skinned ? MeshLayout::Skinned : MeshLayout::Static;
    k.hasDepth = true;
    k.depthTest = true;
    k.depthWrite = mode != AlphaMode::Blend;
    k.depthCompare = CompareOp::GreaterOrEqual;
    k.depthFormat = SurfaceFormat::Depth32F;
    k.cull = doubleSided ? CullMode::None : CullMode::Back;
    // Passe da cena: MSAA e MRT do quadro; MASK por cobertura com MSAA.
    k.sampleCount = static_cast<u8>(passSamples_);
    k.hasColor1 = passMrt_;
    k.alphaToCoverage = passA2C_ && mode == AlphaMode::Mask;
    // A face da frente do glTF (anti-horária vista de fora) continua anti-
    // horária no framebuffer: o giro de 180° em X (glTF → espaço da
    // composição) e o Y para baixo da projeção se cancelam. Travado pelo teste
    // Gpu.Scene3DFrontFaceIsVisibleAndBackFaceIsCulled.
    k.frontFaceCCW = true;
    return k;
}

PipelineKey SceneRenderer::plane_key(bool translucent, bool periodic, bool extruded, bool shattered, bool relief) const noexcept {
    PipelineKey k = relief
        ? PipelineKey::graphics(ShaderId::scene3d_depth_relief_vert, ShaderId::scene3d_depth_relief_frag, SurfaceFormat::RGBA16F, true,
                                BlendMode::Normal)
        : shattered
        ? PipelineKey::graphics(ShaderId::scene3d_shatter_vert, ShaderId::scene3d_shatter_frag, SurfaceFormat::RGBA16F, true,
                                BlendMode::Normal)
        : PipelineKey::graphics((periodic||extruded) ? ShaderId::scene3d_plane_tile_vert : ShaderId::composite_layer_vert,
                                extruded ? ShaderId::scene3d_raster_extrude_frag : periodic ? ShaderId::scene3d_plane_tile_frag : ShaderId::scene3d_plane_frag, SurfaceFormat::RGBA16F, true,
                                BlendMode::Normal);
    k.hasDepth = true;
    k.depthTest = true;
    k.depthWrite = !translucent;               // só pixels opacos podem bloquear o fundo
    k.depthCompare = CompareOp::GreaterOrEqual;
    k.depthFormat = SurfaceFormat::Depth32F;
    k.cull = CullMode::None;                   // camada vista de costas continua visível
    k.sampleCount = static_cast<u8>(passSamples_);
    k.hasColor1 = passMrt_;
    return k;
}

u32 SceneRenderer::pass_samples() const noexcept {
    return gpu_ && antialias_ ? gpu_->capabilities().msaa_samples(std::min(postMsaa_, msaaCap_)) : 1u;
}

void SceneRenderer::collect_pipelines(std::vector<PipelineKey>& out) const {
    // As chaves do passe da cena dependem das amostras (qualidade) e do MRT:
    // aquece o que a qualidade atual pede — modelos com MRT, planos com e sem.
    auto* self = const_cast<SceneRenderer*>(this);
    const u32 savedSamples = passSamples_;
    const bool savedMrt = passMrt_, savedA2C = passA2C_;
    const u32 samples = pass_samples();
    const auto collectSampleCount = [&](u32 count) {
        self->passSamples_ = count;
        self->passMrt_ = true;
        self->passA2C_ = count > 1 && gpu_ && gpu_->capabilities().alphaToOne;
        const usize groundFirst = out.size();   // chão: variantes do reflexo (Ground.cpp)
        for (AlphaMode mode : {AlphaMode::Opaque, AlphaMode::Mask, AlphaMode::Blend}) {
            for (bool twoSided : {false, true}) {
                for (bool skinned : {false, true}) {
                    auto key = key_for(mode, twoSided, skinned);
                    out.push_back(key);
                    if (!twoSided) {
                        key.frontFaceCCW = false;
                        out.push_back(key);
                    }
                }
            }
        }
        collect_ground_pipelines(out, groundFirst, out.size(), passSamples_);
        for (bool skinned : {false, true}) {
            for (bool cutout : {false, true}) {
                out.push_back(shadow_key(skinned, cutout));
                out.push_back(ao_depth_key(skinned, cutout));
                out.push_back(ssr_material_key(skinned, cutout));
            }
        }
        // Sempre no aquecimento: ligar o AO depois não pode compilar no meio da cena.
        {
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_ssr_frag, SurfaceFormat::RGBA16F));
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_ssr_apply_frag, SurfaceFormat::RGBA16F));
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_gtao_frag, SurfaceFormat::RG8));
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_gtao_blur_frag, SurfaceFormat::RG8));
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_volume_frag, SurfaceFormat::RGBA16F));
            out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_volume_apply_frag, SurfaceFormat::RGBA16F));
        }
        out.push_back(plane_key());
        out.push_back(plane_key(true));
        out.push_back(plane_key(false, true));
        out.push_back(plane_key(true, true));
        out.push_back(plane_key(false,false,true));
        out.push_back(plane_key(true,false,true));
        out.push_back(plane_key(false,false,false,false,true));
        out.push_back(plane_key(true,false,false,false,true));
        self->passMrt_ = false;
        // A plane-only group checks this PBR key before its MSAA pass,
        // even though it has no model and no HDR attachment.
        out.push_back(key_for(AlphaMode::Opaque, false, false));
        out.push_back(plane_key());
        out.push_back(plane_key(true));
        out.push_back(plane_key(false, true));
        out.push_back(plane_key(true, true));
        out.push_back(plane_key(false,false,true));
        out.push_back(plane_key(true,false,true));
        out.push_back(plane_key(false,false,false,false,true));
        out.push_back(plane_key(true,false,false,false,true));
        auto sky = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag, SurfaceFormat::RGBA16F);
        sky.hasDepth = true; sky.depthFormat = SurfaceFormat::Depth32F;
        sky.sampleCount = static_cast<u8>(passSamples_);
        sky.hasColor1 = true;
        out.push_back(sky);
        sky.hasColor1 = false;
        out.push_back(sky);
    };
    collectSampleCount(samples);
    // DOF needs resolved depth. Its conservative 1x path must be warm too;
    // the runtime camera may activate the lens later in the same playback.
    if (samples > 1 && gpu_ && !gpu_->capabilities().depthResolveSampleZero) collectSampleCount(1);
    // A background-only sky is a 1x pass without depth or MRT. build also
    // prepares the depth-aware sky key before selecting that direct path.
    auto directSky = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag,
                                           SurfaceFormat::RGBA16F);
    out.push_back(directSky);
    directSky.hasDepth = true; directSky.depthFormat = SurfaceFormat::Depth32F;
    out.push_back(directSky);
    // Pós do grupo.
    out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_tonemap_frag, SurfaceFormat::RGBA16F));
    out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_bloom_down_frag, SurfaceFormat::RGBA16F));
    out.push_back(PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_post_bloom_up_frag,
                                        SurfaceFormat::RGBA16F, true, BlendMode::Add));
    out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_fxaa_frag, SurfaceFormat::RGBA16F));
    {
        out.push_back(PipelineKey::fullscreen(ShaderId::scene3d_post_dof_coc_frag, SurfaceFormat::RGBA16F));
        auto dof = PipelineKey::fullscreen(ShaderId::scene3d_post_dof_frag, SurfaceFormat::RGBA16F);
        dof.hasColor1 = true;
        out.push_back(dof);
    }
    self->passSamples_ = savedSamples;
    self->passMrt_ = savedMrt;
    self->passA2C_ = savedA2C;
}

bool SceneRenderer::uses_environment(const SceneFrame& frame, const std::vector<ScenePlane>* planes) noexcept {
    return wants_hdr(frame) || frame.floor.mode != 0
        || (planes && std::any_of(planes->begin(), planes->end(), [](const ScenePlane& plane) {
            return plane.extrusion.count != 0;
        }));
}

bool SceneRenderer::build(FrameGraph& graph, Arena& arena, const SceneFrame& frame, u32 width, u32 height,
                          u64 frameNumber, FGTexture& outColor, const std::vector<ScenePlane>* planes,
                          const SceneParticleDraw* particles, u32 particleCount, FGTexture* outDepth, FGTexture* outExposureHdr,
                          Vec2 previewJitterPixels, ExposureShadow* exposureShadow) noexcept {
    if (outDepth) *outDepth = FGTexture{};
    if (outExposureHdr) *outExposureHdr = FGTexture{};
    if (frameNumber != statsFrame_) {
        trim_scene_environments(frameNumber);
        stats_ = SceneStats{};
        statsFrame_ = frameNumber;
        // Estado de LOD de primitivas que sumiram há 10 s sai (sem crescer à toa).
        if (lodState_.size() > 4096 || frameNumber % 600 == 0) {
            for (auto it = lodState_.begin(); it != lodState_.end();) {
                if (it->second.lastFrame + 600 < frameNumber) it = lodState_.erase(it); else ++it;
            }
        }
    }
    if (!gpu_ || !shaders_ || width == 0 || height == 0) return false;
    // Ambiente (IBL): o estúdio neutro ou o HDRI do projeto, gerado fora da
    // thread de render; pronto → vale no próximo quadro.
    const bool needsEnvironment = uses_environment(frame, planes);
    request_environment(frame.environment, needsEnvironment);
    const bool ibl = needsEnvironment && irradiance_.valid() && envKey_ == key_of(frame.environment);

    // --- Alvos do passe da cena ----------------------------------------------
    // MSAA (a qualidade pede, o aparelho corta) e MRT: 0 = 2D de exibição,
    // 1 = cena HDR — só quando há luz de cena (modelo, texto 3D, céu). Os
    // multiamostrados e a profundidade são TRANSITÓRIOS (vivem no tile: LAZY no
    // Vulkan, memoryless no Metal); o resolve do fim do passe entrega os de 1
    // amostra. O MSAA num alvo RGBA16F é caro em banda SÓ se sair do tile — e
    // aqui ele não sai.
    // Grupo só de fundo (ver o passe direto do céu mais abaixo): 1 amostra.
    const bool skyOnly = frame.instances.empty() && frame.environment.showBackground && (!planes || planes->empty())
                      && !(particles && particleCount);
    passSamples_ = skyOnly ? 1u : pass_samples();
    passMrt_ = wants_hdr(frame) && !skyOnly;
    // ===== 1.2.0 F2: TRAÇADO DE RAIOS (beta) ====================================
    // Pedido pela composição e permitido pelo aparelho (set_ray_tracing_cap). A
    // sonda usa os mapas do ambiente do grupo: enquanto eles não chegam, e em
    // qualquer falha mais abaixo, o grupo sai pelo renderizador de sempre.
    RayTracingTier rt{};
    if (frame.post.rayTracing && passMrt_ && !skyOnly && !frame.instances.empty()) {
        const u32 mode = std::min(frame.post.rayTracing, ray_tracing_cap());
        if (mode && ibl) rt = ray_tracing_tier(mode);
        // O atlas empilhado (3F × 4F) tem de caber no aparelho.
        while (rt.faceSize >= 64 && rt.faceSize * 4u > gpu_->capabilities().maxTexture2D) rt.faceSize /= 2;
        if (rt.faceSize < 64) rt = RayTracingTier{};
        if (!rt.faceSize) ++stats_.rayTracingFallbacks;
    }
    const bool rtOn = rt.faceSize > 0;
    // Profundidade de campo da lente: precisa da profundidade de 1 amostra.
    // Com MSAA ela sai do resolve da amostra 0; aparelho SEM resolve de
    // profundidade desenha este quadro sem MSAA (o FXAA cobre as bordas, e o
    // DOF desfoca o que está fora do foco de qualquer jeito) em vez de perder
    // o efeito — preview e export iguais em todo aparelho.
    const bool dofOn = passMrt_ && dofTaps_ > 0 && dof_lens(frame.camera, height).active();
    if ((dofOn || outDepth) && passSamples_ > 1 && !gpu_->capabilities().depthResolveSampleZero) passSamples_ = 1;
    passA2C_ = passSamples_ > 1 && gpu_->capabilities().alphaToOne;
    // O pipeline PBR do passe TEM de existir nesta contagem de amostras: sem
    // ele cada desenho era pulado em silêncio e o 3D sumia — no export e na
    // captura (que pedem 4×) mas não no preview do aparelho de entrada (2×).
    // Driver que recusa: desce a contagem (até 1 + FXAA) e lembra.
    if (!skyOnly) {
        while (passSamples_ > 1 && !shaders_->pipeline(key_for(AlphaMode::Opaque, false, false)).ok()) {
            const u32 next = passSamples_ / 2;
            AUREA_LOG_WARN("3D: pipeline PBR com MSAA %ux nao foi criado neste aparelho; usando %ux", passSamples_,
                           next);
            msaaCap_ = std::max(1u, next);
            passSamples_ = pass_samples();
            passA2C_ = passSamples_ > 1 && gpu_->capabilities().alphaToOne;
        }
    }
    const bool msaa = passSamples_ > 1;
    TextureDesc cd;
    cd.width = width;
    cd.height = height;
    cd.format = SurfaceFormat::RGBA16F;
    cd.sampled = true;
    cd.renderTarget = true;
    TextureDesc msd = cd;
    msd.sampleCount = passSamples_;
    msd.sampled = false;
    msd.transient = true;
    TextureDesc dd = cd;
    dd.format = SurfaceFormat::Depth32F;
    dd.sampled = false;
    dd.sampleCount = passSamples_;
    dd.transient = true;
    // Profundidade para quem lê depois: de 1 amostra direto (sem MSAA) ou pelo
    // resolve da amostra 0 (com MSAA, onde o aparelho resolve profundidade).
    const bool depthOut = (outDepth || dofOn) && (!msaa || gpu_->capabilities().depthResolveSampleZero);
    if (depthOut && !msaa) {
        dd.sampled = true;
        dd.transient = false;
    }
    const FGTexture color = graph.create_texture("3d-cor", cd);
    const FGTexture sceneHdr = passMrt_ ? graph.create_texture("3d-hdr", cd) : FGTexture{};
    const FGTexture colorMs = msaa ? graph.create_texture("3d-cor-msaa", msd) : FGTexture{};
    const FGTexture sceneMs = msaa && passMrt_ ? graph.create_texture("3d-hdr-msaa", msd) : FGTexture{};
    const FGTexture depth = graph.create_texture("3d-profundidade", dd);
    FGTexture depthResolved{};
    if (depthOut && msaa) {
        TextureDesc dr = cd;
        dr.format = SurfaceFormat::Depth32F;
        depthResolved = graph.create_texture("3d-profundidade-1x", dr);
    }

    const f32 aspect = static_cast<f32>(width) / static_cast<f32>(height);
    Mat4 proj = frame.camera.imageTransform * camera_projection(frame.camera, aspect);
    if (previewJitterPixels.x != 0.f || previewJitterPixels.y != 0.f)
        proj = Mat4::translation(Vec3{2.f * previewJitterPixels.x / width,
            2.f * previewJitterPixels.y / height, 0.f}) * proj;
    const Mat4 viewProj = proj * frame.camera.view;

    // --- Cabeçalho comum a todos os desenhos do frame ---------------------------
    auto* headerStorage = arena.alloc_array<SceneBlock>(1);
    if (!headerStorage) return false;
    *headerStorage = {};
    SceneBlock& header = *headerStorage;
    header.viewProj = viewProj;
    // A exposição do GRUPO é do pós (vale para céu, modelos e bloom juntos);
    // no shader fica só a de um objeto com ambiente próprio (relativa).
    header.cameraPos = Vec4{frame.camera.position, 1.0f};
    // 0.4.6 GTAO: decidida AQUI, antes de qualquer bloco por desenho/ambiente
    // (todos copiam o cabeçalho). Sem a textura no fim (pipeline faltando), o
    // slot recebe branco = sem AO.
    const bool aoOn = ambientOcclusion_ && frame.post.ao && passMrt_;
    // 1.2.0 F2: AO precisa em frestas e cantos — o traçado sobe o piso do GTAO.
    const u32 aoDirs = std::max(aoDirections_, rt.aoDirections), aoStepCount = std::max(aoSteps_, rt.aoSteps);
    // 0.4.6 SSR: só com algum opaco liso (decidido de novo no pré-passe).
    bool ssrOn = screenReflections_ && frame.post.quality != 1u && passMrt_;
    header.aoParams = Vec4{aoOn ? 1.0f : 0.0f, 0.0f, 1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height)};
    header.envParams = Vec4{frame.environment.intensity, ibl ? 1.0f : 0.0f, static_cast<f32>(prefilteredMips_),
                            frame.environment.rotation};
    header.skyColor = Vec4{frame.environment.sky, 1.0f};
    // w = altura da luz (rad; pbr.frag rotate_env). O ambiente do grupo não inclina.
    header.groundColor = Vec4{frame.environment.ground, 0.0f};
    const u32 lights = static_cast<u32>(std::min<usize>(frame.lights.size(), 4));
    // 0.5.2: yzw = luz ambiente da composição (zero sem luz ambiente: a conta
    // do shader soma zero e a imagem não muda).
    const auto finite_amb = [](f32 v) { return std::isfinite(v) ? std::max(0.0f, v) : 0.0f; };
    header.lightCount = Vec4{static_cast<f32>(lights), finite_amb(frame.ambientLight.x), finite_amb(frame.ambientLight.y),
                             finite_amb(frame.ambientLight.z)};
    for (u32 i = 0; i < lights; ++i) {
        const SceneLight& l = frame.lights[i];
        const f32 type = static_cast<f32>(static_cast<u8>(l.kind));
        header.lightPos[i] = l.kind == LightKindGpu::Directional ? Vec4{(-l.direction).normalized(), type}
                                                                  : Vec4{l.position, type};
        header.lightColor[i] = Vec4{l.color * l.intensity, l.range};
        header.lightSpot[i] = Vec4{l.direction.normalized(), std::cos(l.outerCone)};
        const f32 cloudCoreRadius = 0.35f * std::max(1.0f, frame.camera.pixelsPerMeter);
        header.lightSpot2[i] = Vec4{std::cos(l.innerCone), std::clamp(l.shadowStrength, 0.0f, 1.0f), 0,
                                  cloudCoreRadius * cloudCoreRadius};
    }
    // 0.5.1: sombra de contato: o sol que projeta sombra, ou o primeiro direcional.
    i32 contactSun = -1;
    for (u32 i = 0; aoOn && frame.post.contactShadowStrength > 0.0f && i < lights; ++i) {
        if (frame.lights[i].kind != LightKindGpu::Directional) continue;
        if (contactSun < 0 || (frame.lights[i].castShadows && !frame.lights[static_cast<u32>(contactSun)].castShadows)) contactSun = static_cast<i32>(i);
    }
    header.aoParams.y = aoOn && contactSun >= 0 ? static_cast<f32>(contactSun + 1) : 0.0f;
    // 0.4.6: sombra das luzes LOCAIS (ponto e spot com "projeta sombra"), até 2,
    // num atlas de faces (ponto: 6 de cubo; spot: 1). O BAIXO não tem.
    // 1.2.0 F2: com o traçado de raios, até 4 (todas as luzes da cena), também no BAIXO.
    struct LocalShadow { u32 firstTile; bool spot; f32 nearZ, farZ, tanHalf; Vec3 pos, fwd; };
    LocalShadow localShadows[4]{};
    u32 localCount = 0, localTiles = 0;
    u32 localTile = lodHysteresis_ ? 512u : 1024u;   // prévia / export
    const u32 maxLocalShadows = rtOn ? 4u : 2u;
    if ((frame.post.quality != 1u || rtOn) && passMrt_) {
        for (u32 i = 0; i < lights && localCount < maxLocalShadows; ++i) {
            const SceneLight& l = frame.lights[i];
            if (!l.castShadows || l.kind == LightKindGpu::Directional) continue;
            LocalShadow ls{};
            ls.spot = l.kind == LightKindGpu::Spot;
            ls.firstTile = localTiles;
            ls.nearZ = 2.0f;
            ls.farZ = l.range > 0.0f ? std::max(l.range, 10.0f) : 40000.0f;
            ls.tanHalf = ls.spot ? std::tan(std::clamp(l.outerCone * 1.1f, 0.05f, 1.48f)) : 1.0f;
            ls.pos = l.position;
            ls.fwd = l.direction.normalized();
            localTiles += ls.spot ? 1u : 6u;
            header.lightSpot2[i].z = static_cast<f32>(localCount + 1);
            const Vec4 info{static_cast<f32>(ls.firstTile), ls.spot ? 1.0f : 0.0f, ls.nearZ, ls.farZ};
            if (localCount < 2) {
                header.localShadow[localCount] = info;
                header.localShadowPos[localCount] = Vec4{ls.pos, ls.tanHalf};
                header.localShadowDir[localCount] = Vec4{ls.fwd, 2e-5f};
            } else {   // 3ª e 4ª: só o pbr_rt.frag lê (fim do bloco)
                header.rtLocalShadow[localCount - 2] = info;
                header.rtLocalShadowPos[localCount - 2] = Vec4{ls.pos, ls.tanHalf};
                header.rtLocalShadowDir[localCount - 2] = Vec4{ls.fwd, 2e-5f};
            }
            localShadows[localCount++] = ls;
        }
    }
    const u32 localCols = 4u, localRows = std::max(1u, (localTiles + localCols - 1) / localCols);
    // Quatro luzes de ponto = 24 faces: o atlas desce o tile para caber na GPU.
    if (rtOn) {
        const u32 maxSide = std::max(256u, gpu_->capabilities().maxTexture2D);
        while (localTile > 128u && std::max(localCols, localRows) * localTile > maxSide) localTile /= 2;
    }
    header.localAtlas = Vec4{static_cast<f32>(localCols), static_cast<f32>(localRows), 1.0f / static_cast<f32>(localTile),
                             localTiles ? 1.0f : 0.0f};
    // 1.2.0 F2: a sonda e a caixa da cena. A sonda fica NA CÂMERA: ela vê, em
    // todas as direções, o que a câmera veria (a tela inteira e o que está
    // fora dela), então o raio que acha uma superfície da tela acha a mesma
    // superfície na sonda — e um centro "da caixa" cairia dentro do objeto do
    // meio. A caixa cobre os modelos (inclusive os fora da tela) e a câmera.
    // Os blocos de material copiam o cabeçalho logo abaixo: os parâmetros do
    // traçado entram aqui, antes deles.
    Vec3 rtCenter{}, rtMin{}, rtMax{};
    f32 rtNear = 1.0f;
    u32 rtLevels = 0;
    if (rtOn) {
        Aabb box;
        struct Emitter { Vec3 center; f32 radius; Vec3 color; f32 power; };
        std::vector<Emitter> emitters;
        for (const SceneInstance& inst : frame.instances) {
            if (!inst.asset || inst.holdout || inst.asset->volumetricCloud || !inst.asset->bounds.valid()) continue;
            const Aabb worldBox = inst.asset->bounds.transformed(inst.world);
            box.add(worldBox);
            // Emissivos (cor × força, com o ajuste de material da camada) viram
            // luzes de área esféricas: o vizinho recebe a luz mesmo onde a sonda
            // não vê a face acesa. Sem sombra (aproximação documentada).
            Vec3 best{};
            f32 bestLuma = 0.0f;
            for (usize m = 0; m < inst.asset->materials.size(); ++m) {
                const Material& src = inst.asset->materials[m];
                if (src.unlit || src.holdout) continue;
                Vec3 e = src.emissive;
                f32 strength = src.emissiveStrength;
                for (const MaterialOverride& over : inst.pose().materials) {
                    if (over.materialIndex != static_cast<u32>(m)) continue;
                    if (over.mask & 64) e.x = over.emissive.x;
                    if (over.mask & 128) e.y = over.emissive.y;
                    if (over.mask & 256) e.z = over.emissive.z;
                    if (over.mask & 512) strength = over.emissiveStrength;
                    break;
                }
                const Vec3 radiance = e * (std::isfinite(strength) ? std::max(strength, 0.0f) : 0.0f);
                const f32 luma = 0.2126f * radiance.x + 0.7152f * radiance.y + 0.0722f * radiance.z;
                if (std::isfinite(luma) && luma > bestLuma) { bestLuma = luma; best = radiance; }
            }
            if (bestLuma > 0.05f) {
                const Vec3 ext = worldBox.extent();
                const f32 radius = std::max(1.0f, (ext.x + ext.y + ext.z) / 6.0f);
                emitters.push_back(Emitter{worldBox.center(), radius, best, bestLuma * radius * radius});
            }
        }
        const Vec3 camera = frame.camera.position;
        const bool cameraOk = std::isfinite(camera.x) && std::isfinite(camera.y) && std::isfinite(camera.z);
        if (cameraOk) box.add(camera);
        if (!box.valid()) box.add(Vec3{});
        const Vec3 pad = Vec3{1, 1, 1} * std::max(4.0f, 0.05f * box.extent().length());
        rtMin = box.min - pad;
        rtMax = box.max + pad;
        rtCenter = cameraOk ? camera : (rtMin + rtMax) * 0.5f;
        std::sort(emitters.begin(), emitters.end(), [](const Emitter& a, const Emitter& b) { return a.power > b.power; });
        const u32 emitCount = static_cast<u32>(std::min<usize>(emitters.size(), 4));
        for (u32 i = 0; i < emitCount; ++i) {
            header.rtEmitPos[i] = Vec4{emitters[i].center, emitters[i].radius};
            header.rtEmitColor[i] = Vec4{emitters[i].color, 0.0f};
        }
        header.rtParams3 = Vec4{static_cast<f32>(emitCount), 0.0f, 0.0f, 0.0f};
        const f32 diag = (rtMax - rtMin).length();
        rtNear = std::max(0.25f, 0.0005f * diag);
        for (u32 side = rt.faceSize; side >= 8u; side /= 2) ++rtLevels;   // até faces de 8 px
        const f32 ppm = std::max(1.0f, frame.camera.pixelsPerMeter);
        header.rtProbe = Vec4{rtCenter, 1.0f};
        header.rtBoxMin = Vec4{rtMin, static_cast<f32>(rtLevels)};
        header.rtBoxMax = Vec4{rtMax, static_cast<f32>(rt.faceSize)};
        header.rtParams = Vec4{std::clamp(frame.post.rayTracingGi, 0.0f, 2.0f), static_cast<f32>(rt.reflectionSteps),
                               static_cast<f32>(rt.diffuseDirections), static_cast<f32>(rt.diffuseSteps)};
        // Raio das luzes locais (12 cm, a lâmpada de estúdio) e espessura do vidro
        // (20 cm, no máximo 3% da cena) no mundo.
        header.rtParams2 = Vec4{static_cast<f32>(rt.localBlockerTaps), static_cast<f32>(rt.localPcfTaps),
                                0.12f * ppm, std::min(0.2f * ppm, 0.03f * diag)};
    }

    // Luz rebatida juntada em meia resolução: o tamanho é o do pré-passe de
    // profundidade. Só os fragmentos avançados do traçado leem (slot 7).
    const u32 giWidth = std::max(1u, width / 2u), giHeight = std::max(1u, height / 2u);
    if (rtOn) header.rtLight = Vec4{1.0f, static_cast<f32>(giWidth), static_cast<f32>(giHeight), 0.0f};
    // Vidro que desvia o fundo: a cena opaca desenhada antes, em meia resolução
    // na prévia. No BAIXO e sem MRT o vidro continua a transparência simples.
    const bool glassOn = passMrt_ && frame.post.quality != 1u;
    const u32 glassDiv = lodHysteresis_ ? 2u : 1u;
    const u32 glassWidth = std::max(1u, width / glassDiv), glassHeight = std::max(1u, height / glassDiv);

    // --- Lista de desenho ------------------------------------------------------
    struct EnvSlot {
        u64 key;
        const SceneBlock* block;
        TextureHandle irradiance{}, prefiltered{}, brdf{};
        u64 sampler = 0;
    };

    struct Draw {
        const GpuModel* model;
        const GpuPrimitive* prim;
        const GpuMaterial* material;
        const SceneBlock* block;
        MeshPush push;
        PipelineHandle pipeline;
        f32 viewDepth;
        i32 materialIndex;           ///< authored index; never a process address
        bool skinned;
        bool morph;
        usize morphPos, morphShade;
        u32 firstIndex, indexCount;   ///< o nível de detalhe escolhido
        u32 instanceCount;            ///< > 1 = instanciado (instBase no SSBO)
        const EnvSlot* env = nullptr; ///< ambiente deste objeto (v22)
        /// 1.2.0 F2: desenha com o pbr_rt.frag (slots 5/6 = sonda). `basePipeline`
        /// é o mesmo desenho no pbr.frag — a volta quando a sonda não sai.
        bool rt = false;
        PipelineHandle basePipeline{};
        bool advanced = false;        ///< fragmento avançado: o slot 7 é o fundo do vidro ou a luz rebatida
        Aabb box{};                   ///< caixa no mundo (inválida = não se sabe: skin e morph)
    };
    // Nível de detalhe pelo tamanho na tela: diâmetro projetado da caixa.
    const f32 pxPerUnit = static_cast<f32>(height) * 0.5f / std::tan(frame.camera.fovY * 0.5f);
    auto pick_lod = [&](const GpuPrimitive& p, const Aabb& sizeBounds, const Mat4& world, const Mat4& viewFromLocal,
                        u64 stateKey, u32& first, u32& count) {
        first = p.firstIndex;
        count = p.indexCount;
        if (p.lodLevels <= 1 || !p.bounds.valid()) return;
        const Vec3 c = viewFromLocal.transform_point(p.bounds.center());
        const f32 depth = std::max(std::fabs(c.z), frame.camera.nearZ);
        const f32 sx = Vec3{world.col[0].x, world.col[0].y, world.col[0].z}.length();
        const f32 sy = Vec3{world.col[1].x, world.col[1].y, world.col[1].z}.length();
        const f32 sz = Vec3{world.col[2].x, world.col[2].y, world.col[2].z}.length();
        const f32 diameter = sizeBounds.extent().length() * std::max(sx, std::max(sy, sz));
        // Viés do preview (HeavyQuality::lodBias < 1 troca antes para a malha
        // simplificada); o export usa 1.
        const f32 px = diameter / depth * pxPerUnit * lodBias_;
        auto level_at = [](f32 v, f32 k) { return v < 60.0f * k ? 2u : (v < 160.0f * k ? 1u : 0u); };
        u32 level = level_at(px, 1.0f);
        if (lodHysteresis_) {
            // Histerese: engrossa só abaixo de 85% do limiar, refina só acima
            // de 115% — um tamanho oscilando em cima do limiar não troca a
            // malha a cada quadro (o "popping" que pisca).
            auto it = lodState_.find(stateKey);
            if (it != lodState_.end()) {
                const u32 prev = it->second.level;
                const u32 coarser = level_at(px, 0.85f), finer = level_at(px, 1.15f);
                level = coarser > prev ? coarser : (finer < prev ? finer : prev);
            }
            LodState& st = lodState_[stateKey];
            st.level = static_cast<u8>(level);
            st.lastFrame = frameNumber;
        }
        level = std::min(level, p.lodLevels - 1);
        first = p.lodFirst[level];
        count = p.lodCount[level];
    };
    // Ambiente por objeto (v22): cada ambiente distinto usado no quadro tem o
    // seu cabeçalho (parâmetros) e o seu conjunto de mapas na GPU. Sem nenhum
    // objeto com ambiente próprio, é só o do grupo — o caminho de sempre.
    // Draw commands execute after this builder returns. Their environment
    // pointers must live in the frame arena, not a local vector. At most one
    // distinct environment per instance plus the scene environment is needed.
    auto* envSlots = arena.alloc_array<EnvSlot>(frame.instances.size() + 1);
    if (!envSlots) return false;
    usize envCount = 1;
    envSlots[0] = EnvSlot{ibl ? envKey_ : ~0ull, &header, ibl ? irradiance_ : envCube_, ibl ? prefiltered_ : envCube_,
                         ibl ? iblLut_ : brdfLut_, 0};
    auto env_of = [&](const SceneInstance& inst) -> const EnvSlot* {
        if (!inst.ownEnvironment) return &envSlots[0];
        const u64 k = key_of(inst.environment);
        // Maps are shared by HDRI, but exposure/intensity/rotation/colors are
        // per object. A matching scene HDRI must not erase an own override.
        for (usize i = 1; i < envCount; ++i) {
            const EnvSlot& e = envSlots[i];
            const SceneBlock& b = *e.block;
            if (e.key == k && b.cameraPos.w == inst.environment.exposure
                && b.envParams.x == inst.environment.intensity && b.envParams.w == inst.environment.rotation
                && b.groundColor.w == inst.environment.elevation
                && b.skyColor.x == inst.environment.sky.x && b.skyColor.y == inst.environment.sky.y
                && b.skyColor.z == inst.environment.sky.z && b.groundColor.x == inst.environment.ground.x
                && b.groundColor.y == inst.environment.ground.y && b.groundColor.z == inst.environment.ground.z) return &e;
        }
        const EnvSet* set = environment_set(inst.environment, frameNumber, environmentWait_);
        auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
        if (!b) return &envSlots[0];
        *b = header;
        b->cameraPos.w = inst.environment.exposure;
        b->envParams = Vec4{inst.environment.intensity, set ? 1.0f : 0.0f,
                            set ? static_cast<f32>(set->mips) : 1.0f, inst.environment.rotation};
        b->skyColor = Vec4{inst.environment.sky, 1.0f};
        // w = altura da luz do objeto (rad): o mapa inclina junto com o giro.
        b->groundColor = Vec4{inst.environment.ground, std::isfinite(inst.environment.elevation) ? inst.environment.elevation : 0.0f};
        // Missing maps use this object's analytic sky/ground, never a different
        // HDRI from the scene or an earlier object while the worker runs.
        envSlots[envCount] = EnvSlot{k, b, set ? set->irradiance : envCube_,
                                    set ? set->prefiltered : envCube_, set ? set->brdf : brdfLut_, 0};
        return &envSlots[envCount++];
    };

    // Stable per-frame copies change factors only; texture/buffer handles remain shared.
    std::shared_ptr<std::deque<GpuMaterial>> overriddenMaterials;
    auto copy_material = [&](const GpuMaterial* source) -> GpuMaterial& {
        if (!overriddenMaterials) overriddenMaterials = std::make_shared<std::deque<GpuMaterial>>();
        overriddenMaterials->push_back(*source);
        return overriddenMaterials->back();
    };
    // MOSTRAR INTERIOR (SceneInstance::doubleSided): cópia de dupla face por
    // material de ORIGEM — dois objetos iguais com o interior ligado dividem a
    // mesma cópia e continuam instanciados juntos.
    SceneLookup<const GpuMaterial*, const GpuMaterial*> twoSidedCopies;
    auto two_sided = [&](const GpuMaterial* source) -> const GpuMaterial* {
        if (source->factors.doubleSided) return source;
        if (auto found = twoSidedCopies.find(source)) return *found;
        auto& mat = copy_material(source);
        mat.factors.doubleSided = true;
        twoSidedCopies.emplace(source, &mat);
        return &mat;
    };
    // Recorte (SceneInstance::holdout): uma cópia por material de origem.
    SceneLookup<const GpuMaterial*, const GpuMaterial*> holdoutCopies, holdoutTwoSidedCopies;
    auto holdout_of = [&](const GpuMaterial* source, bool twoSided) -> const GpuMaterial* {
        auto& cache = twoSided ? holdoutTwoSidedCopies : holdoutCopies;
        if (auto found = cache.find(source)) return *found;
        auto& mat = copy_material(source);
        mat.factors.holdout = true;
        mat.factors.unlit = true;
        mat.factors.doubleSided = mat.factors.doubleSided || twoSided;
        // Transparente não recorta nada: vira opaco. MASK mantém o corte (folhas).
        if (mat.factors.alphaMode == AlphaMode::Blend) mat.factors.alphaMode = AlphaMode::Opaque;
        cache.emplace(source, &mat);
        return &mat;
    };
    SceneLookup<std::pair<const SceneInstance*, i32>, const GpuMaterial*, ScenePairHash> materialCopies;
    SceneLookup<MaterialOverrideKey, const GpuMaterial*, MaterialOverrideKeyHash> identicalMaterialCopies;
    auto material_for = [&](const SceneInstance& inst, const GpuModel& model, i32 index) -> const GpuMaterial* {
        const GpuMaterial* source = index >= 0 && index < static_cast<i32>(model.materials.size()) ? &model.materials[index] : &model.defaultMaterial;
        if (inst.holdout) return holdout_of(source, inst.doubleSided);
        // 0.5.4 Cartoon: o CONTORNO leva a cor e a largura (NDC, metal/rugosidade
        // da cópia — o shader do contorno não usa PBR) desta instância.
        // toonParam > 0 = desenha; os ajustes de material não mexem nele.
        if (source->factors.toon == 2) {
            const auto cacheKey = std::make_pair(&inst, index);
            if (auto found = materialCopies.find(cacheKey)) return *found;
            auto& mat = copy_material(source);
            const Vec2 ndc = inst.pose().outlineNdc;
            const Vec4 ink = inst.pose().outlineColor;
            mat.factors.baseColor = Vec4{ink.x, ink.y, ink.z, 1.0f};
            mat.factors.metallic = std::isfinite(ndc.x) ? std::max(0.0f, ndc.x) : 0.0f;
            mat.factors.roughness = std::isfinite(ndc.y) ? std::max(0.0f, ndc.y) : 0.0f;
            mat.factors.toonParam = mat.factors.metallic > 0.0f && mat.factors.roughness > 0.0f ? 1.0f : 0.0f;
            mat.factors.doubleSided = false;
            mat.factors.unlit = false;
            materialCopies.emplace(cacheKey, &mat);
            return &mat;
        }
        // The common unedited model needs neither a copy nor a per-node lookup.
        if (inst.pose().materials.empty() && !inst.doubleSided && !inst.unlitColors
            && !(inst.sceneLightsFileUnlit && source->factors.unlit)
            && !(inst.fileLobes && (source->factors.fileLobeMask || source->factors.undeclaredSurface))) return source;
        const auto cacheKey = std::make_pair(&inst, index);
        if (auto found = materialCopies.find(cacheKey)) return *found;
        bool hasOverride = false;
        auto values = MaterialOverrideValues::from(source->factors);
        if (inst.fileLobes) {
            const Material& file = source->factors;
            for (u32 i = 0; i < kMaterialLobeCount; ++i)
                if (file.fileLobeMask & (1u << i)) values.factors[kFirstMaterialLobe + i] = file.fileLobes[i];
            values.lobeMask |= file.fileLobeMask;
            // O arquivo não disse nada: 1,0 de metal e 1,0 de rugosidade dão um
            // cinza morto. Um dielétrico semifosco é o palpite honesto.
            if (file.undeclaredSurface) { values.factors[4] = 0.0f; values.factors[5] = 0.6f; }
            hasOverride = file.fileLobeMask != 0 || file.undeclaredSurface;
        }
        for (const auto& over : inst.pose().materials) if (index >= 0 && over.materialIndex == static_cast<u32>(index) && (over.mask || over.finishProfile)) {
            values.finishProfile = has_metal_finish(over.finishProfile) || has_library_surface(over.finishProfile) ? over.finishProfile : 0;
            // Visual pronto: nada do arquivo sobra nos canais avançados.
            if (values.finishProfile) {
                values.lobeMask = 0;
                const LobeValues neutral = neutral_lobes();
                std::copy(neutral.begin(), neutral.end(), values.factors.begin() + kFirstMaterialLobe);
            }
            if (over.mask & 1) values.factors[0] = over.baseColor.x;
            if (over.mask & 2) values.factors[1] = over.baseColor.y;
            if (over.mask & 4) values.factors[2] = over.baseColor.z;
            if (over.mask & 8) {
                values.factors[3] = over.baseColor.w;
                // Opaque glTF factors ignore alpha. An explicit opacity edit
                // opts this instance into blending, preserving the source mode.
                if (values.alphaMode == AlphaMode::Opaque && over.baseColor.w < 1.0f)
                    values.alphaMode = AlphaMode::Blend;
            }
            if (over.mask & 16) values.factors[4] = over.metallic;
            if (over.mask & 32) values.factors[5] = over.roughness;
            // v76: EMISSÃO do material (cor linear e força). Sem os bits, a do
            // arquivo: o projeto antigo desenha bit a bit igual.
            if (over.mask & 64) values.factors[6] = over.emissive.x;
            if (over.mask & 128) values.factors[7] = over.emissive.y;
            if (over.mask & 256) values.factors[8] = over.emissive.z;
            if (over.mask & 512) values.factors[9] = std::max(0.0f, over.emissiveStrength);
            if (over.mask & 48) values.unlit = false; // An explicit PBR edit opts this instance into lighting.
            for (u32 i = 0; i < kMaterialLobeCount; ++i) {
                const u32 bit = 1u << (kFirstMaterialLobe + i);
                if (over.mask & bit) values.factors[kFirstMaterialLobe + i] = over.lobes[i];
            }
            values.lobeMask |= over.mask >> kFirstMaterialLobe;
            hasOverride = true;
            break;
        }
        // Relatório #21: com a luz da cena valendo, o "sem iluminação" do arquivo sai.
        if (inst.sceneLightsFileUnlit && values.unlit) { values.unlit = false; hasOverride = true; }
        if (hasOverride || inst.unlitColors) {
            values.unlit = values.unlit || inst.unlitColors;
            values.doubleSided = values.doubleSided || inst.doubleSided;
            MaterialOverrideKey key, original;
            const bool cacheable = material_override_key(source, values, key);
            if (cacheable && material_override_key(source, MaterialOverrideValues::from(source->factors), original)
                && key == original) {
                // A neutral override can retain the original immutable material.
            } else if (const auto* found = cacheable ? identicalMaterialCopies.find(key) : nullptr) {
                source = *found;
            } else {
                auto& mat = copy_material(source);
                values.apply(mat.factors);
                mat.finishProfile = values.finishProfile;
                if (mat.finishProfile) {
                    mat.factors.clearcoat = 0.0f;
                    mat.factors.transmission = 0.0f;
                }
                // Os canais que o shader de sempre já conhece moram nos campos dele.
                Material& f = mat.factors;
                f.surface = library_surface(mat.finishProfile);
                if (inst.fileLobes && !mat.finishProfile) {
                    f.surface.medium = f.fileMedium;
                    f.surface.filmIor = f.fileFilmIor;
                }
                const auto set = [&](MaterialLobe id, f32& field) { if (f.lobeMask & (1u << lobe_index(id))) field = lobe(f, id); };
                set(MaterialLobe::Clearcoat, f.clearcoat);
                set(MaterialLobe::ClearcoatRoughness, f.clearcoatRoughness);
                set(MaterialLobe::Transmission, f.transmission);
                set(MaterialLobe::Ior, f.ior);
                source = &mat;
                if (cacheable) identicalMaterialCopies.emplace(key, source);
            }
        } else if (inst.doubleSided) source = two_sided(source);
        // Copies are immutable and owned by the same per-build deque captured
        // by GPU readers. Equal overrides share pointers only for this build.
        materialCopies.emplace(cacheKey, source); return source;
    };
    // Letra do texto 3D sumindo (SceneInstance::nodeOpacity): cópia do
    // material com a opacidade multiplicada, misturada como transparente.
    SceneLookup<std::pair<const GpuMaterial*, u32>, const GpuMaterial*, ScenePairHash> fadedCopies;
    auto faded = [&](const GpuMaterial* source, f32 alpha) -> const GpuMaterial* {
        const u32 q = static_cast<u32>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
        if (q >= 255) return source;
        const auto cacheKey = std::make_pair(source, q);
        if (auto found = fadedCopies.find(cacheKey)) return *found;
        auto& mat = copy_material(source);
        mat.factors.baseColor.w *= static_cast<f32>(q) / 255.0f;
        mat.factors.alphaMode = AlphaMode::Blend;
        fadedCopies.emplace(cacheKey, &mat);
        return &mat;
    };
    std::vector<Draw> opaque, blended;
    // "Trocar textura 3D": cópia do material com a imagem no lugar da textura
    // de cor (uv do próprio modelo, repetido), cor base branca para a imagem
    // sair com as cores dela. Uma cópia por (material, imagem, repetição).
    SceneLookup<std::pair<const GpuMaterial*, u64>, const GpuMaterial*, ScenePairHash> texturedCopies;
    auto textured = [&](const GpuMaterial* source, const SceneNodeTexture& swap) -> const GpuMaterial* {
        if (!swap.texture.valid()) return source;
        u32 repeatBits = 0;
        std::memcpy(&repeatBits, &swap.repeat, sizeof repeatBits);
        u64 key = swap.texture.id * 1099511628211ull ^ repeatBits;
        // v76: deslocamento e giro da textura (o rolar já vem somado ao
        // deslocamento). Zeros = a chave de antes: a mesma cópia de sempre.
        const f32 transform[3]{swap.offset.x, swap.offset.y, swap.rotation};
        for (const f32 v : transform) {
            u32 bits = 0;
            std::memcpy(&bits, &v, sizeof bits);
            if (bits) key = (key ^ (static_cast<u64>(bits) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2))) * 0xbf58476d1ce4e5b9ull;
        }
        const auto cacheKey = std::make_pair(source, key);
        if (auto found = texturedCopies.find(cacheKey)) return *found;
        auto& mat = copy_material(source);
        mat.tex[0] = swap.texture;
        mat.explicitBaseTexture = true;
        if (mat.factors.alphaMode == AlphaMode::Opaque) mat.factors.alphaMode = AlphaMode::Mask;
        mat.graphBase = FGTexture{};   // a troca por parte vence a textura do material
        mat.samp[0] = swapSampler_;
        const f32 repeat = std::isfinite(swap.repeat) && swap.repeat > 0.0f ? swap.repeat : 1.0f;
        mat.factors.baseColorTex.offset = Vec2{std::isfinite(swap.offset.x) ? swap.offset.x : 0.0f,
                                               std::isfinite(swap.offset.y) ? swap.offset.y : 0.0f};
        mat.factors.baseColorTex.scale = Vec2{repeat, repeat};
        mat.factors.baseColorTex.rotation = std::isfinite(swap.rotation) ? swap.rotation : 0.0f;

        mat.factors.baseColorTex.texCoord = 0;
        mat.factors.baseColor.x = mat.factors.baseColor.y = mat.factors.baseColor.z = 1.0f;
        texturedCopies.emplace(cacheKey, &mat);
        return &mat;
    };
    // 0.3.6 TEXTURA DO MATERIAL: imagem (TextureHandle) ou a camada da
    // composição já desenhada neste quadro (FGTexture, ligada no passe). UV do
    // próprio modelo, sem a transformação do mapa antigo. Uma cópia por
    // (material, textura, cor mantida).
    auto material_textured = [&](const GpuMaterial* source, const SceneMaterialTexture& t) -> const GpuMaterial* {
        const bool layer = t.layerImage.valid();
        if (!layer && !t.texture.valid()) return source;
        const u64 key = (layer ? (0x8000000000000000ull | t.layerImage.index) : t.texture.id * 1099511628211ull)
                      ^ (t.keepColor ? 0x4000000000000000ull : 0ull) ^ 0x2000000000000000ull;
        const auto cacheKey = std::make_pair(source, key);
        if (auto found = texturedCopies.find(cacheKey)) return *found;
        auto& mat = copy_material(source);
        mat.tex[0] = layer ? TextureHandle{} : t.texture;
        mat.explicitBaseTexture = true;
        mat.graphBase = layer ? t.layerImage : FGTexture{};
        if (mat.factors.alphaMode == AlphaMode::Opaque) mat.factors.alphaMode = AlphaMode::Mask;
        mat.samp[0] = swapSampler_;
        mat.factors.baseColorTex.offset = Vec2{0.0f, 0.0f};
        mat.factors.baseColorTex.scale = Vec2{1.0f, 1.0f};
        mat.factors.baseColorTex.rotation = 0.0f;
        mat.factors.baseColorTex.texCoord = 0;
        if (!t.keepColor) mat.factors.baseColor.x = mat.factors.baseColor.y = mat.factors.baseColor.z = 1.0f;
        texturedCopies.emplace(cacheKey, &mat);
        return &mat;
    };
    // Cópias com a mesma cor usam o mesmo material: continuam num desenho só.
    std::map<std::pair<const GpuMaterial*, std::array<f32, 4>>, const GpuMaterial*> tintCopies;
    auto tinted = [&](const GpuMaterial* source, const Vec4& fill) -> const GpuMaterial* {
        if (!(fill.w > 0) || source->factors.toon == 2 || source->factors.holdout) return source;
        auto& known = tintCopies[{source, {fill.x, fill.y, fill.z, fill.w}}];
        if (known) return known;
        auto& mat = copy_material(source);
        known = &mat;
        const f32 w = std::clamp(fill.w, 0.f, 1.f);
        mat.factors.baseColor.x += (fill.x - mat.factors.baseColor.x) * w;
        mat.factors.baseColor.y += (fill.y - mat.factors.baseColor.y) * w;
        mat.factors.baseColor.z += (fill.z - mat.factors.baseColor.z) * w;
        return &mat;
    };
    SceneLookup<std::pair<const GpuMaterial*, u32>, const GpuMaterial*, ScenePairHash> celCopies;
    auto cel_shaded = [&](const GpuMaterial* source, u32 bands) -> const GpuMaterial* {
        if (!bands || source->factors.toon == 2 || source->factors.holdout) return source;
        const auto key = std::make_pair(source, bands);
        if (auto found = celCopies.find(key)) return *found;
        auto& mat = copy_material(source);
        mat.factors.toon = 3;
        mat.factors.toonParam = static_cast<f32>(bands);
        mat.factors.transmission = 0.0f;
        celCopies.emplace(key, &mat);
        return &mat;
    };
    // Equal object profiles share an EnvSlot, but a shared HDRI alone does
    // not make their lighting parameters equal. Keep those uniform blocks apart.
    SceneLookup<std::pair<const GpuMaterial*, const EnvSlot*>, const SceneBlock*, ScenePairHash> blocks;

    auto block_for = [&](const GpuMaterial* gm, const EnvSlot* env) -> const SceneBlock* {
        const auto cacheKey = std::make_pair(gm, env);
        if (auto found = blocks.find(cacheKey)) return *found;
        auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
        if (!b) return nullptr;
        *b = header;
        if (env->block != &header) {
            // Parâmetros do ambiente deste objeto; o material sobrescreve o
            // resto logo abaixo.
            b->cameraPos.w = env->block->cameraPos.w;
            b->envParams = env->block->envParams;
            b->skyColor = env->block->skyColor;
            b->groundColor = env->block->groundColor;
        }
        const Material& m = gm->factors;
        b->baseColor = m.baseColor;
        b->emissive = Vec4{m.emissive * m.emissiveStrength, 0.0f};
        b->mr = Vec4{m.metallic, m.roughness, m.normalScale, m.occlusionStrength};
        if (has_metal_finish(gm->finishProfile)) {
            const MetalFinish finish = metal_finish(gm->finishProfile);
            b->metalFinish = Vec4{finish.anisotropy, finish.direction, finish.amount,
                                  1.0f + static_cast<f32>(finish.pattern)};
            b->texMask1[1] = (gm->explicitBaseTexture || m.authoredBaseColorTexture) ? 1 : 0;
        }
        // MASK com MSAA vira o modo 3 (recorte por cobertura, ver pbr.frag).
        const f32 alphaMode = m.alphaMode == AlphaMode::Mask && passA2C_ ? 3.0f
                            : static_cast<f32>(static_cast<u8>(m.alphaMode));
        // z: 2 recorte, 1 unlit, 0 PBR; 0.5.4 Cartoon: −1 − brilho (cel, −2..−1)
        // e −4 contorno (mr.xy = largura em NDC, lida também no vértice).
        const f32 shading = m.holdout ? 2.0f : m.toon == 2 ? -4.0f : m.toon == 3 ? -5.0f - m.toonParam
                          : m.toon == 1 ? -1.0f - std::clamp(m.toonParam, 0.0f, 1.0f) : m.unlit ? 1.0f : 0.0f;
        b->alpha = Vec4{m.alphaCutoff, alphaMode, shading, m.doubleSided ? 1.0f : 0.0f};
        // Verniz (pintura de carro), IOR/specular (F0 do dielétrico) e
        // transmissão (vidro fino) — lidos do glTF e antes ignorados.
        b->clearcoat = Vec4{std::clamp(m.clearcoat, 0.0f, 1.0f), std::clamp(m.clearcoatRoughness, 0.0f, 1.0f),
                            std::clamp(m.ior, 1.0f, 3.0f), std::clamp(m.specular, 0.0f, 1.0f)};
        b->specularColor = Vec4{m.specularColor.x, m.specularColor.y, m.specularColor.z, std::clamp(m.transmission, 0.0f, 1.0f)};
        if (material_shader(*gm) != MaterialShader::Basic) {
            using L = MaterialLobe;
            b->lobes = Vec4{lobe(m, L::Anisotropy), lobe(m, L::AnisotropyAngle) * kPi, lobe(m, L::Subsurface), 0.0f};
            // Penugem com a cor do pano, clareada; a do arquivo já vem com cor.
            const f32 sheen = lobe(m, L::Sheen);
            const f32 peak = std::max({m.baseColor.x, m.baseColor.y, m.baseColor.z, 1e-3f});
            const Vec3 tint = Vec3{m.baseColor.x, m.baseColor.y, m.baseColor.z} * (0.55f / peak) + Vec3{0.45f, 0.45f, 0.45f};
            const f32 filePeak = std::max({m.sheenColor.x, m.sheenColor.y, m.sheenColor.z});
            const bool fileSheen = filePeak > 0.0f && m.surface.pattern == SurfacePattern::None && !has_library_surface(gm->finishProfile);
            b->sheen = Vec4{(fileSheen ? m.sheenColor * (1.0f / filePeak) : tint) * sheen, std::max(lobe(m, L::SheenRoughness), 0.3f)};
            b->film = Vec4{lobe(m, L::Iridescence), film_ior(m.surface.filmIor, m.metallic), lobe(m, L::FilmThickness), 0.0f};
            b->volume = Vec4{m.surface.medium, lobe(m, L::Thickness)};   // w vira mundo por objeto
            b->glass = Vec4{lobe(m, L::Dispersion), 0.0f, static_cast<f32>(glassWidth), static_cast<f32>(glassHeight)};
            b->surface = Vec4{static_cast<f32>(m.surface.pattern), lobe(m, L::PatternAmount), lobe(m, L::PatternScale), lobe(m, L::WearScale)};
            b->surfaceColor = Vec4{m.surface.second.x * m.baseColor.x, m.surface.second.y * m.baseColor.y,
                                   m.surface.second.z * m.baseColor.z, 0.0f};
            b->wear = Vec4{lobe(m, L::Scratches), lobe(m, L::Dust), lobe(m, L::Fingerprints), lobe(m, L::Wear)};
            if (has_library_surface(gm->finishProfile))   // 4 = sem as texturas de cor e metal do arquivo
                b->texMask1[1] = 4 | (gm->explicitBaseTexture || m.authoredBaseColorTexture ? 1 : 0);
        }
        const TextureRef* refs[5] = {&m.baseColorTex, &m.metallicRoughnessTex, &m.normalTex, &m.occlusionTex, &m.emissiveTex};
        for (int k = 0; k < 5; ++k) {
            b->uvXform[k] = Vec4{refs[k]->offset.x, refs[k]->offset.y, refs[k]->scale.x, refs[k]->scale.y};
            // Cor de base vinda de uma camada mora em graphBase: sem contar ela o shader
            // pulava a textura e o objeto saía branco.
            const i32 has = gm->tex[k].valid() || (k == 0 && gm->graphBase.valid()) ? 1 : 0;
            if (k < 4) {
                (&b->uvRot0.x)[k] = refs[k]->rotation;
                b->uvSet0[k] = static_cast<i32>(refs[k]->texCoord);
                b->texMask0[k] = has;
            } else {
                b->uvRot1.x = refs[k]->rotation;
                b->uvSet1[0] = static_cast<i32>(refs[k]->texCoord);
                b->texMask1[0] = has;
            }
        }
        blocks.emplace(cacheKey, b);
        return b;
    };
    // O desenho e a espessura do vidro medem-se no tamanho do OBJETO: um bloco por
    // escala (cópias iguais dividem o mesmo e continuam instanciadas juntas).
    SceneLookup<std::pair<const SceneBlock*, u64>, const SceneBlock*, ScenePairHash> sizedBlocks;
    auto block_sized = [&](const SceneBlock* source, const SceneInstance& inst, const Mat4& world, bool glass) -> const SceneBlock* {
        const auto axis = [](const Mat4& m, u32 c) { return Vec3{m.col[c].x, m.col[c].y, m.col[c].z}.length(); };
        const Vec3 ext = inst.asset->bounds.valid() ? inst.asset->bounds.extent() : Vec3{1, 1, 1};
        const f32 size = std::max({axis(inst.world, 0) * ext.x, axis(inst.world, 1) * ext.y, axis(inst.world, 2) * ext.z, 1e-6f});
        const Vec4 frameScale{axis(world, 0) / size, axis(world, 1) / size, axis(world, 2) / size, 0.0f};
        const f32 thickness = source->volume.w * size;
        u64 key = glass ? 0x9e3779b97f4a7c15ull : 0ull;
        for (const f32 v : {frameScale.x, frameScale.y, frameScale.z, thickness}) {
            u32 bits = 0;
            std::memcpy(&bits, &v, sizeof bits);
            key = (key ^ (static_cast<u64>(bits) + 0x9e3779b97f4a7c15ull + (key << 6) + (key >> 2))) * 0xbf58476d1ce4e5b9ull;
        }
        const auto cacheKey = std::make_pair(source, key);
        if (auto found = sizedBlocks.find(cacheKey)) return *found;
        auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
        if (!b) return nullptr;
        *b = *source;
        b->surfaceFrame = frameScale;
        b->volume.w = thickness;
        b->glass.y = glass ? static_cast<f32>(kGlassLevels) : 0.0f;
        sizedBlocks.emplace(cacheKey, b);
        return b;
    };

    // Resolve GPU assets once for this build. Morph, shadow and color share
    // the result; repeated instances also share the immutable topology lists.
    auto* instanceModels = arena.alloc_array<const GpuModel*>(frame.instances.size());
    if (!instanceModels && !frame.instances.empty()) return false;
    SceneLookup<u64, const GpuModel*> buildModels;
    for (usize i = 0; i < frame.instances.size(); ++i) {
        const SceneInstance& inst = frame.instances[i];
        instanceModels[i] = nullptr;
        if (!inst.asset) continue;
        if (auto found = buildModels.find(inst.assetKey)) instanceModels[i] = *found;
        else {
            instanceModels[i] = model(inst.assetKey, *inst.asset);
            buildModels.emplace(inst.assetKey, instanceModels[i]);
            if (auto it = models_.find(inst.assetKey); it != models_.end()) it->second.lastFrame = frameNumber;
        }
        // model() já marcou o motivo; um modelo que falhou de vez não volta a
        // marcar o quadro incompleto aqui (0.5.2, E1).
        if (!instanceModels[i]) {
            const auto it = models_.find(inst.assetKey);
            if (it == models_.end() || !it->second.failed) mark_incomplete(__FILE__, __LINE__);
        }
    }

    // Juntas de todas as instâncias num SSBO só; cada desenho com skin recebe
    // o deslocamento da sua skin no push constant (normalCol[0].w).
    std::vector<u32> newJointBase;
    BufferHandle joints{};
    bool cachedJoints = exposureShadow && exposureShadow->joints.valid() && std::equal(
        frame.instances.begin(), frame.instances.end(), exposureShadow->jointSource->instances.begin(),
        exposureShadow->jointSource->instances.end(), [](const SceneInstance& a, const SceneInstance& b) {
            return &a.pose() == &b.pose() || (a.pose().jointMatrices.empty() && b.pose().jointMatrices.empty());
        });
    if (cachedJoints) {
        joints = exposureShadow->joints;
    } else {
        newJointBase.resize(frame.instances.size());
        usize total = 0;
        std::unordered_map<const SceneInstance*, u32> jointOffsets;
        std::vector<std::pair<const SceneInstance*, u32>> jointUploads;
        for (usize i = 0; i < frame.instances.size(); ++i) {
            const auto& pose = frame.instances[i].pose();
            if (pose.jointMatrices.empty()) continue;
            auto [entry, fresh] = jointOffsets.try_emplace(&pose, static_cast<u32>(total));
            newJointBase[i] = entry->second;
            if (fresh) {
                jointUploads.emplace_back(&pose, entry->second);
                total += pose.jointMatrices.size();
            }
        }
        if (total > 0) {
            const BufferHandle buf = take_upload(jointPool_, total * sizeof(Mat4));
            void* ptr = nullptr;
            if (buf.valid() && gpu_->map_buffer(buf, ptr).ok() && ptr) {
                auto* dst = static_cast<Mat4*>(ptr);
                for (const auto& [pose, offset] : jointUploads) {
                    const auto& jm = pose->jointMatrices;
                    std::copy(jm.begin(), jm.end(), dst + offset);
                }
                gpu_->unmap_buffer(buf);
                joints = buf;
                ++stats_.jointUploads;
                if (exposureShadow) {
                    exposureShadow->jointSource = &frame;
                    exposureShadow->joints = joints;
                    exposureShadow->jointBase = std::move(newJointBase);
                    cachedJoints = true;
                }
            } else mark_incomplete(__FILE__, __LINE__);
        }
    }
    const auto& instJointBase = cachedJoints ? exposureShadow->jointBase : newJointBase;

    // --- Morph (blend shapes): deformação na CPU, um bloco por primitiva -------
    // (instância, nó, primitiva) → deslocamento no buffer do quadro. Só entra
    // quem tem alvo E peso ≠ 0; o resto desenha direto da malha na GPU.
    std::vector<MorphJob> newMorphJobs;
    BufferHandle morphBuf{};
    // Buffer contents depend on source geometry and weight values only. A
    // moving camera, material or world transform leaves them unchanged.
    // "Deformar 3D" depends on the operator stack and on the node matrices too.
    const auto sameDeform = [](const SceneInstance& a, const SceneInstance& b) {
        if (!a.deform && !b.deform) return true;
        if (!a.deform || !b.deform || (a.deform != b.deform && !(*a.deform == *b.deform))) return false;
        const auto &x = a.pose().nodeWorld, &y = b.pose().nodeWorld;
        return &x == &y || (x.size() == y.size() && (x.empty() || std::memcmp(x.data(), y.data(), x.size() * sizeof(Mat4)) == 0));
    };
    bool cachedMorph = exposureShadow && exposureShadow->morph.valid() && std::equal(
        frame.instances.begin(), frame.instances.end(), exposureShadow->morphSource->instances.begin(),
        exposureShadow->morphSource->instances.end(), [&](const SceneInstance& a, const SceneInstance& b) {
            return a.asset == b.asset && a.assetKey == b.assetKey && sameDeform(a, b)
                && (&a.pose() == &b.pose() || a.pose().morphWeights == b.pose().morphWeights);
        });
    if (cachedMorph) {
        morphBuf = exposureShadow->morph;
    } else {
        usize bytes = 0;
        // Animated copies own separate weight vectors even when their pose is
        // identical. Share by exact values, within this build only: material,
        // world transform and animation time still belong to each instance.
        struct MorphKey { const Primitive* first; const std::vector<f32>* second; const deform3d::Stack* deform; const Mat4* space; };
        struct MorphHash {
            usize operator()(const MorphKey& key) const noexcept {
                usize hash = std::hash<const Primitive*>{}(key.first);
                for (f32 weight : *key.second)
                    hash = (hash ^ std::hash<f32>{}(weight)) * usize{16777619};
                return hash;
            }
        };
        struct MorphEqual {
            bool operator()(const MorphKey& a, const MorphKey& b) const noexcept {
                return a.first == b.first && (a.second == b.second || *a.second == *b.second)
                    && (a.deform == b.deform || (a.deform && b.deform && *a.deform == *b.deform))
                    && (a.space == b.space || (a.space && b.space && std::memcmp(a.space, b.space, sizeof(Mat4)) == 0));
            }
        };
        std::unordered_map<MorphKey, usize, MorphHash, MorphEqual> morphUploads;
        for (usize ii = 0; ii < frame.instances.size(); ++ii) {
            const SceneInstance& inst = frame.instances[ii];
            const GpuModel* gm = instanceModels[ii];
            if (!gm) continue;
            const std::vector<Node>& nodes = inst.asset->nodes;
            const bool bends = inst.deform && !inst.deform->ops.empty();
            for (u32 n : bends ? gm->drawableNodes : gm->morphNodes) {
                const i32 mi = nodes[n].mesh;
                const Mesh& mesh = inst.asset->meshes[static_cast<usize>(mi)];
                const std::vector<f32>* w = n < inst.pose().morphWeights.size() && !inst.pose().morphWeights[n].empty()
                                          ? &inst.pose().morphWeights[n] : &mesh.morphWeights;
                bool any = false;
                for (f32 v : *w) any = any || std::fabs(v) > 1e-5f;
                if (!any && !bends) continue;
                const Mat4* space = bends && nodes[n].skin < 0 && n < inst.pose().nodeWorld.size() ? &inst.pose().nodeWorld[n] : nullptr;
                for (usize k = 0; k < mesh.primitives.size(); ++k) {
                    const Primitive& p = mesh.primitives[k];
                    if ((!any || p.morphTargets.empty()) && (!bends || p.positions.empty())) continue;
                    MorphJob j{ii, n, k, &p, w, bytes, 0};
                    if (bends) { j.deform = inst.deform.get(); j.space = space; }
                    auto [entry, fresh] = morphUploads.try_emplace(MorphKey{&p, w, j.deform, j.space}, newMorphJobs.size());
                    j.owner = entry->second;
                    if (!fresh) {
                        const auto& original = newMorphJobs[j.owner];
                        j.posOffset = original.posOffset; j.shadeOffset = original.shadeOffset;
                        newMorphJobs.push_back(j);
                        continue;
                    }
                    bytes += p.positions.size() * sizeof(Vec3);
                    j.shadeOffset = bytes;
                    bytes += p.positions.size() * sizeof(ShadingVertex);
                    bytes = (bytes + 255) & ~usize(255);
                    newMorphJobs.push_back(j);
                }
            }
        }
        if (bytes > 0) {
            const BufferHandle buf = take_upload(morphPool_, bytes);
            void* ptr = nullptr;
            if (buf.valid() && gpu_->map_buffer(buf, ptr).ok() && ptr) {
                u8* base = static_cast<u8*>(ptr);
                std::vector<ActiveMorphTarget> activeTargets;
                std::vector<Vec3> morphedPositions, morphedNormals;
                deform3d::Streams bentHere;
                std::map<std::pair<const SceneAsset*, bool>, Aabb> bendBoxes;
                for (usize jobIndex = 0; jobIndex < newMorphJobs.size(); ++jobIndex) {
                    MorphJob& j = newMorphJobs[jobIndex];
                    if (j.owner != jobIndex) { j.bounds = newMorphJobs[j.owner].bounds; continue; }
                    const Primitive& p = *j.src;
                    auto* pos = reinterpret_cast<Vec3*>(base + j.posOffset);
                    auto* sh = reinterpret_cast<ShadingVertex*>(base + j.shadeOffset);
                    const usize nv = p.positions.size();
                    ++stats_.morphUploads;
                    stats_.morphVertices += nv;
                    select_active_morph_targets(p, *j.weights, activeTargets);
                    std::shared_ptr<const deform3d::Streams> bentCached;
                    const deform3d::Streams* bent = nullptr;
                    if (j.deform) {
                        const auto& owner = frame.instances[j.inst].asset;
                        const bool skinned = owner->nodes[j.node].skin >= 0;
                        const auto [box, freshBox] = bendBoxes.try_emplace({owner.get(), skinned});
                        if (freshBox) box->second = deform3d::reference_box(*owner, skinned);
                        const Mat4 space = j.space ? *j.space : Mat4::identity();
                        if (activeTargets.empty()) {
                            bentCached = deform3d::cached_streams(owner, p, *j.deform, space, box->second);
                            bent = bentCached.get();
                        } else {
                            morphedPositions.resize(nv); morphedNormals.resize(nv);
                            for (usize v = 0; v < nv; ++v) deform_morph_vertex(p, v, activeTargets, morphedPositions[v], morphedNormals[v]);
                            if (deform3d::deform_primitive(p, *j.deform, space, box->second, morphedPositions.data(), morphedNormals.data(), bentHere))
                                bent = &bentHere;
                        }
                        if (bent && (bent->positions.size() != nv || bent->normals.size() != nv)) bent = nullptr;
                    }
                    for (usize v = 0; v < nv; ++v) {
                        Vec3 P, N;
                        if (bent) { P = bent->positions[v]; N = bent->normals[v]; }
                        else deform_morph_vertex(p, v, activeTargets, P, N);
                        pos[v] = P;
                        j.bounds.add(P);
                        ShadingVertex s{};
                        const Vec3 nn = N.normalized();
                        s.normal[0] = nn.x; s.normal[1] = nn.y; s.normal[2] = nn.z;
                        const Vec4 tg = bent && v < bent->tangents.size() ? bent->tangents[v]
                                      : v < p.tangents.size() ? p.tangents[v] : Vec4{1, 0, 0, 1};
                        s.tangent[0] = tg.x; s.tangent[1] = tg.y; s.tangent[2] = tg.z; s.tangent[3] = tg.w;
                        const Vec2 a = v < p.uv0.size() ? p.uv0[v] : Vec2{0, 0};
                        const Vec2 b = v < p.uv1.size() ? p.uv1[v] : a;
                        s.uv0[0] = a.x; s.uv0[1] = a.y;
                        s.uv1[0] = b.x; s.uv1[1] = b.y;
                        s.color = v < p.colors.size() ? p.colors[v] : 0xFFFFFFFFu;
                        sh[v] = s;
                    }
                }
                gpu_->unmap_buffer(buf);
                morphBuf = buf;
                stats_.morphUploadBytes += bytes;
                if (exposureShadow) {
                    exposureShadow->morphSource = &frame;
                    exposureShadow->morph = morphBuf;
                    exposureShadow->morphJobs = std::move(newMorphJobs);
                    cachedMorph = true;
                }
            } else {
                mark_incomplete(__FILE__, __LINE__);
                newMorphJobs.clear();
            }
        }
    }
    const auto& morphJobs = cachedMorph ? exposureShadow->morphJobs : newMorphJobs;
    auto morph_for = [&](usize ii, usize n, usize k) -> const MorphJob* {
        // Jobs are appended in (instance, node, primitive) order. Binary search
        // avoids a full job scan for each color and shadow draw, without a map.
        const auto key = std::make_tuple(ii, n, k);
        const auto found = std::lower_bound(morphJobs.begin(), morphJobs.end(), key,
            [](const MorphJob& job, const auto& value) { return std::tie(job.inst, job.node, job.prim) < value; });
        if (found != morphJobs.end() && std::tie(found->inst, found->node, found->prim) == key) return &*found;
        return nullptr;
    };


    // --- Sombra da luz principal ------------------------------------------------
    // Ortográfica ao longo da primeira direcional com sombra, ajustada à caixa
    // dos PROJETORES no espaço da luz: vista da luz, a sombra de um objeto cai
    // dentro da pegada dele — receptor fora dela nunca está na sombra, então o
    // mapa inteiro serve aos texels que importam (antes: esfera da cena ×1,25).
    // Estável: o lado é quantizado em degraus de 2^(1/4) e o centro preso à
    // grade de texels do espaço da luz — o objeto que anda não faz a sombra
    // dos outros "nadar", e a câmera não entra no ajuste. As caixas são as da
    // pose ATUAL: nó animado (matriz do nó), morph (caixa deformada) e skin
    // (união das juntas × caixa da primitiva, conservadora e barata).
    struct ShadowDraw {
        const GpuModel* model;
        const GpuPrimitive* prim;
        const GpuMaterial* cutout;
        MeshPush push;   // model = luz ← local; normalCol[0].x = início das juntas
        PipelineHandle pipeline;
        bool skinned;
        bool morph;
        usize morphPos;
        usize morphShade;
        u32 instanceCount;
    };
    std::vector<ShadowDraw> shadowDraws;
    Mat4 shadowMatrix = Mat4::identity();
    i32 shadowLight = -1;
    for (u32 i = 0; i < frame.lights.size() && i < 4; ++i) {
        if (frame.lights[i].castShadows && frame.lights[i].kind == LightKindGpu::Directional) {
            shadowLight = static_cast<i32>(i);
            break;
        }
    }
    // Nível (HeavyQuality → set_quality): amostras do PCF e da busca de
    // bloqueadores do PCSS. ShadowSettings da composição só sobe o piso.
    static constexpr u32 kPcfTaps[4] = {8, 16, 24, 32};
    static constexpr u32 kBlockerTaps[4] = {0, 0, 12, 16};
    const u32 shadowTier = std::min(shadowFilter_, 3u);
    // 1.2.0 F2: com o traçado de raios a direcional tem PCSS sempre (sombra
    // nítida no contato que abre com a distância), com o piso de amostras do nível.
    const u32 pcfTaps = std::clamp(std::max({kPcfTaps[shadowTier], frame.shadow.pcfSamples, rt.sunPcfTaps}), 1u, 32u);
    const u32 blockerTaps = std::max(kBlockerTaps[shadowTier] ? kBlockerTaps[shadowTier] : (frame.shadow.softShadows ? 8u : 0u),
                                     rt.sunBlockerTaps);
    // O export pede 4096; a GPU manda no teto (maxImageDimension2D) — um
    // mapa maior que ela não é criado e o quadro do export sairia sem 3D.
    const u32 mapCap = std::min(std::clamp(gpu_->capabilities().maxTexture2D, 256u, 4096u), shadowCap_);
    const u32 mapSize = std::clamp(std::max(shadowSize_, std::min(frame.shadow.mapResolution, 4096u)), 256u, mapCap);
    Vec4 shadowParams2{};
    f32 shadowBiasDepth = 0.0f;
    const bool reuseShadow = [&] {
        if (!exposureShadow || !exposureShadow->texture.valid() || !exposureShadow->source
            || exposureShadow->params.w != static_cast<f32>(shadowLight)) return false;
        if (shadowLight < 0) return true;  // shared cleared depth texel
        // Quality and lights are fixed across this graph's exposure samples.
        // Only camera-independent, exactly identical casters can share depth.
        const auto& source = exposureShadow->source->instances;
        return std::equal(frame.instances.begin(), frame.instances.end(), source.begin(), source.end(),
            [&](const SceneInstance& current, const SceneInstance& saved) {
                if (!current.castShadows && !saved.castShadows) return true;
                return current.castShadows == saved.castShadows
                    && current.asset.get() == saved.asset.get() && current.assetKey == saved.assetKey
                    && sameDeform(current, saved) && current.sharedPose && current.sharedPose == saved.sharedPose
                    && current.replicaOpacity == saved.replicaOpacity && current.holdout == saved.holdout
                    && current.doubleSided == saved.doubleSided && current.unlitColors == saved.unlitColors
                    && std::memcmp(current.world.col, saved.world.col, sizeof(current.world.col)) == 0;
            });
    }();
    if (shadowLight >= 0 && !reuseShadow) {
        PipelineHandle shadowPipelines[2][2]{};
        const SceneLight& sl = frame.lights[static_cast<usize>(shadowLight)];
        const Vec3 fwd = sl.direction.normalized();
        const Vec3 upRef = std::fabs(fwd.y) > 0.95f ? Vec3{1, 0, 0} : Vec3{0, -1, 0};
        const Vec3 right = upRef.cross(fwd).normalized();
        const Vec3 up = fwd.cross(right);
        // Luz ← mundo, só rotação: a grade de texels vive neste espaço.
        Mat4 lightRot;
        lightRot.col[0] = Vec4{right.x, up.x, fwd.x, 0};
        lightRot.col[1] = Vec4{right.y, up.y, fwd.y, 0};
        lightRot.col[2] = Vec4{right.z, up.z, fwd.z, 0};
        lightRot.col[3] = Vec4{0, 0, 0, 1};
        Aabb ls;   // projetores, no espaço da luz
        for (usize instIndex = 0; instIndex < frame.instances.size(); ++instIndex) {
            const SceneInstance& inst = frame.instances[instIndex];
            if (!inst.asset || !inst.castShadows || inst.asset->volumetricCloud) continue;
            const GpuModel* gm = instanceModels[instIndex];
            if (!gm) continue;
            const std::vector<Node>& nodes = inst.asset->nodes;
            for (u32 n : gm->drawableNodes) {
                const i32 mi = nodes[n].mesh;
                const f32 opacity = n < inst.pose().nodeOpacity.size() ? inst.pose().nodeOpacity[n] : 1.0f;
                if (opacity * inst.replicaOpacity < 0.5f) continue;
                const i32 skinIndex = nodes[n].skin;
                const bool skinnedNode = joints.valid() && skinIndex >= 0
                                       && skinIndex < static_cast<i32>(inst.pose().skinJointOffset.size()) && gm->skin.valid();
                const Mat4 world = skinnedNode ? inst.world
                                               : inst.world * (n < inst.pose().nodeWorld.size() ? inst.pose().nodeWorld[n] : Mat4::identity());
                Aabb skinBox;   // primitivas com skin deste nó (espaço de bind)
                for (usize primIndex = 0; primIndex < gm->meshes[mi].size(); ++primIndex) {
                    const GpuPrimitive& p = gm->meshes[mi][primIndex];
                    const MorphJob* mj = morph_for(instIndex, n, primIndex);
                    const auto& primitive = inst.asset->meshes[mi].primitives[primIndex];
                    const GpuMaterial* mat = material_for(inst, *gm, nodes[n].material_for(primitive));
                    if (mat->factors.alphaMode == AlphaMode::Blend || mat->factors.transmission > 0.0f) continue;
                    if (mat->factors.toon == 2) continue;   // contorno do Cartoon: só no passe de cor
                    const bool sk = skinnedNode && p.skinned;
                    const auto* cutout = cutout_material(mat);
                    auto& pipe = shadowPipelines[sk][cutout != nullptr];
                    if (!pipe.valid()) {
                        const auto found = shaders_->pipeline(shadow_key(sk, cutout != nullptr));
                        if (!found.ok()) { mark_incomplete(__FILE__, __LINE__); continue; }
                        pipe = *found;
                    }
                    ShadowDraw sd{};
                    sd.model = gm;
                    sd.prim = &p;
                    sd.cutout = cutout;
                    sd.push.model = world;   // × luz depois do ajuste
                    sd.push.normalCol[0].x = sk ? static_cast<f32>(instJointBase[instIndex]
                                                                    + inst.pose().skinJointOffset[static_cast<usize>(skinIndex)]) : 0.0f;
                    sd.pipeline = pipe;
                    sd.skinned = sk;
                    sd.morph = mj != nullptr;
                    sd.morphPos = mj ? mj->posOffset : 0;
                    sd.morphShade = mj ? mj->shadeOffset : 0;
                    sd.instanceCount = 1;
                    shadowDraws.push_back(sd);
                    const Aabb& box = mj && mj->bounds.valid() ? mj->bounds : p.bounds;
                    if (sk) skinBox.add(box);
                    else if (box.valid()) ls.add(box.transformed(lightRot * world));
                }
                if (skinBox.valid()) {
                    const usize first = inst.pose().skinJointOffset[static_cast<usize>(skinIndex)];
                    const usize last = static_cast<usize>(skinIndex) + 1 < inst.pose().skinJointOffset.size()
                                     ? inst.pose().skinJointOffset[static_cast<usize>(skinIndex) + 1] : inst.pose().jointMatrices.size();
                    const Mat4 lw = lightRot * inst.world;
                    for (usize j = first; j < last && j < inst.pose().jointMatrices.size(); ++j)
                        ls.add(skinBox.transformed(lw * inst.pose().jointMatrices[j]));
                }
            }
        }
        if (ls.valid() && !shadowDraws.empty()) {
            // Folga: o raio máximo da penumbra (2·tan do raio angular da luz,
            // até 0,12 do mapa — common/shadow.glsl) dos dois lados + 4%;
            // depois o degrau de 2^(1/4).
            const f32 extent = std::max(ls.max.x - ls.min.x, ls.max.y - ls.min.y);
            const f32 maxPenumbra = std::min(2.0f * std::max(sl.sourceRadius, 0.0f), 0.12f);
            f32 size = std::max(extent * 1.04f / (1.0f - 2.0f * maxPenumbra), 1.0f);
            size = std::exp2(std::ceil(std::log2(size) * 4.0f) * 0.25f);
            const f32 texelWorld = size / static_cast<f32>(mapSize);
            const f32 cx = std::round((ls.min.x + ls.max.x) * 0.5f / texelWorld) * texelWorld;
            const f32 cy = std::round((ls.min.y + ls.max.y) * 0.5f / texelWorld) * texelWorld;
            // Profundidade: só os projetores (o receptor atrás do último fica
            // em 1 no shader e continua recebendo). Mesmo degrau na faixa.
            const f32 zPad = std::max((ls.max.z - ls.min.z) * 0.05f, 4.0f * texelWorld);
            f32 zSpan = std::max((ls.max.z - ls.min.z + 2.0f * zPad) * 1.02f, 1.0f);
            zSpan = std::exp2(std::ceil(std::log2(zSpan) * 4.0f) * 0.25f);
            const f32 zStep = zSpan / 64.0f;
            const f32 z0 = std::floor((ls.min.z - zPad) / zStep) * zStep;
            Mat4 ortho;
            ortho.col[0] = Vec4{2.0f / size, 0, 0, 0};
            ortho.col[1] = Vec4{0, 2.0f / size, 0, 0};
            ortho.col[2] = Vec4{0, 0, 1.0f / zSpan, 0};
            ortho.col[3] = Vec4{-cx * 2.0f / size, -cy * 2.0f / size, -z0 / zSpan, 1};
            const Mat4 lightViewProj = ortho * lightRot;
            // NDC → uv do mapa (o Y do Vulkan já desce com o v da textura).
            Mat4 toUv;
            toUv.col[0] = Vec4{0.5f, 0, 0, 0};
            toUv.col[1] = Vec4{0, 0.5f, 0, 0};
            toUv.col[3] = Vec4{0.5f, 0.5f, 0, 1};
            shadowMatrix = toUv * lightViewProj;
            for (ShadowDraw& d : shadowDraws) d.push.model = lightViewProj * d.push.model;
            // Unidades do shader (common/shadow.glsl): viés em profundidade,
            // normal offset em px, k = tan·R/S (raio uv por profundidade), S/R.
            shadowBiasDepth = std::max(sl.shadowBias, 0.0f) / 0.001f * 0.5f * texelWorld / zSpan;
            const f32 normalOffset = std::max(frame.shadow.normalBias, 0.0f) / 0.02f * 1.5f * texelWorld;
            shadowParams2 = Vec4{std::max(sl.sourceRadius, 0.0f) * zSpan / size, normalOffset, size / zSpan,
                                 static_cast<f32>(blockerTaps)};
        } else {
            shadowDraws.clear();
        }
    }
    const bool shadowsOn = reuseShadow ? exposureShadow->params.x > 0.f : !shadowDraws.empty();
    header.shadowMatrix = shadowMatrix;
    header.shadowParams = Vec4{shadowsOn ? static_cast<f32>(pcfTaps) : 0.0f, 1.0f / static_cast<f32>(mapSize),
                               shadowBiasDepth, static_cast<f32>(shadowLight)};
    header.shadowParams2 = shadowParams2;
    // Sem sombra o mapa é 1×1 limpo: o slot de comparação do PBR precisa de uma
    // textura de PROFUNDIDADE (Metal: depth2d; Vulkan: formato com comparação).
    FGTexture shadowTex;
    if (reuseShadow) {
        shadowTex = exposureShadow->texture;
        shadowMatrix = exposureShadow->matrix;
        shadowBiasDepth = exposureShadow->params.z;
        header.shadowMatrix = exposureShadow->matrix;
        header.shadowParams = exposureShadow->params;
        header.shadowParams2 = exposureShadow->params2;
    } else {
        TextureDesc sd;
        sd.width = sd.height = shadowsOn ? mapSize : 1u;
        sd.format = SurfaceFormat::Depth32F;
        sd.sampled = true;
        sd.renderTarget = true;
        shadowTex = graph.create_texture("3d-sombra", sd);
        if (shadowsOn) stats_.shadowMapSize = std::max(stats_.shadowMapSize, mapSize);
    }

    // --- Motion blur 3D por vetores (0.3.2, SceneFrame::velocity) -------------
    // Um desenho por primitiva OPACA/MASK, antes do instancing: cada instância
    // tem as próprias pontas do obturador. Transparente não entra (o Renderer
    // não liga o caminho com transparente na cena).
    struct VelocityBlock { Mat4 clipFromLocal; Vec4 baseColor; Vec4 alpha; Vec4 uvXform; Vec4 uvRot; Vec4 limits; };
    static_assert(sizeof(VelocityBlock) == 144, "espelho de shaders/scene3d/motion/vectors_block.glsl");
    struct VelocityPush { Mat4 begin, end; };
    static_assert(sizeof(VelocityPush) == binding::kPushConstantBytes, "duas mat4: o mínimo garantido do Vulkan");
    struct VelocityDraw {
        const GpuModel* model;
        const GpuPrimitive* prim;
        VelocityPush push;
        const VelocityBlock* block;
        PipelineHandle pipeline;
        TextureHandle base;
        SamplerHandle sampler;
        bool skinned, morph;
        usize morphPos, morphShade;
        u32 firstIndex, indexCount;
    };
    const bool velocityOn = frame.velocity.enabled && passMrt_ && !skyOnly;
    std::vector<VelocityDraw> velocityDraws;
    const f32 velocityLimit = velocity_max_length(width, height);
    const SamplerHandle velocitySampler = shaders_->sampler(CommonSampler::LinearRepeat);
    PipelineKey lastColorKey{};
    PipelineHandle lastColorPipeline{};
    // 1.2.0 F2: variante do traçado e os objetos fora da tela que só a sonda vê.
    PipelineKey lastRtKey{};
    PipelineHandle lastRtPipeline{};
    bool lastRtTried = false;
    std::vector<Draw> rtOffscreen;

    for (usize instIndex = 0; instIndex < frame.instances.size(); ++instIndex) {
        const SceneInstance& inst = frame.instances[instIndex];
        if (!inst.asset) continue;
        const GpuModel* gm = instanceModels[instIndex];
        if (!gm) continue;
        const std::vector<Node>& nodes = inst.asset->nodes;
        const EnvSlot* instanceEnv = nullptr;
        SceneLookup<const SceneBlock*, const SceneBlock*> sampleBlocks;
        std::vector<cloud3d::Draw> cloudDraws;
        for (u32 n : gm->drawableNodes) {
            const i32 mi = nodes[n].mesh;
            const f32 nodeAlpha = inst.replicaOpacity * (n < inst.pose().nodeOpacity.size() ? inst.pose().nodeOpacity[n] : 1.0f);
            if (nodeAlpha <= 0.004f) continue;   // letra ainda invisível: nada a desenhar
            // Malha com skin: a pose vem das juntas (já no espaço da cena do
            // modelo); o nó da malha não entra (regra do glTF).
            const i32 skinIndex = nodes[n].skin;
            const bool skinnedNode = joints.valid() && skinIndex >= 0
                                   && skinIndex < static_cast<i32>(inst.pose().skinJointOffset.size())
                                   && gm->skin.valid();
            const Mat4 world = skinnedNode ? inst.world
                                           : inst.world * (n < inst.pose().nodeWorld.size() ? inst.pose().nodeWorld[n] : Mat4::identity());
            const Mat4 clipFromLocal = (inst.cameraOverride ? inst.sampleViewProj : viewProj) * world;
            Mat4 viewFromLocal;
            bool viewReady = false;
            bool mirrored = false;
            Vec4 normalCols[3]{};
            bool normalReady = false;
            for (usize primIndex = 0; primIndex < gm->meshes[mi].size(); ++primIndex) {
                const GpuPrimitive& p = gm->meshes[mi][primIndex];
                const MorphJob* mj = morph_for(instIndex, n, primIndex);
                // Morph already computed exact deformed bounds above. Skin still
                // needs its joint-space bounds before it can be safely culled.
                const Aabb& drawBounds = mj ? mj->bounds : p.bounds;
                // A nuvem com o kit de céu desenha caixas maiores que o cubo
                // (largura, banco): o recorte fica com o shader.
                const bool cloudKit = inst.asset->volumetricCloud && inst.cloud;
                // 1.2.0 F2: fora da tela, mas com traçado de raios, o objeto ainda
                // entra na SONDA (aparece no reflexo, na refração e na luz que
                // rebate); no passe principal ele continua de fora.
                const bool offscreen = !(skinnedNode && p.skinned) && !cloudKit
                                     && outside_frustum(clipFromLocal, drawBounds, frame.camera.nearZ);
                if (offscreen) {
                    ++stats_.culledPrimitives;
                    if (!rtOn || inst.asset->volumetricCloud || inst.holdout) continue;
                }
                const auto& primitive = inst.asset->meshes[mi].primitives[primIndex];
                const i32 materialIndex = nodes[n].material_for(primitive);
                const GpuMaterial* mat = material_for(inst, *gm, materialIndex);
                // Contorno do Cartoon com largura 0 (ou recorte): nada a desenhar.
                if (mat->factors.toon == 2 && (mat->factors.holdout || !(mat->factors.toonParam > 0.0f))) continue;
                for (const SceneMaterialTexture& own : inst.materialTextures)
                    if (materialIndex >= 0 && own.material == static_cast<u32>(materialIndex)) { mat = material_textured(mat, own); break; }
                for (const SceneNodeTexture& swap : inst.nodeTextures)
                    if (swap.node == n) { mat = textured(mat, swap); break; }
                mat = faded(mat, nodeAlpha);
                if (n < inst.pose().nodeFill.size()) mat = tinted(mat, inst.pose().nodeFill[n]);
                mat = tinted(mat, inst.replicaTint);
                mat = cel_shaded(mat, inst.celBands);
                // Opacidade 0 (o ajuste do material ou a letra sumida) = nada:
                // o vidro físico manteria o reflexo e a peça "invisível" ainda
                // apareceria como uma caixa clara.
                if (mat->factors.alphaMode == AlphaMode::Blend && mat->factors.baseColor.w <= 0.001f) continue;
                if (!viewReady) {
                    viewFromLocal = (inst.cameraOverride ? inst.sampleView : frame.camera.view) * world;
                    const Vec3 worldX{world.col[0].x, world.col[0].y, world.col[0].z};
                    const Vec3 worldY{world.col[1].x, world.col[1].y, world.col[1].z};
                    const Vec3 worldZ{world.col[2].x, world.col[2].y, world.col[2].z};
                    mirrored = worldX.dot(worldY.cross(worldZ)) < 0.0f;
                    viewReady = true;
                }
                const bool skinDraw = skinnedNode && p.skinned;
                // Vidro (KHR_materials_transmission) mistura como transparente:
                // o que está atrás aparece e o reflexo continua inteiro.
                const bool cloud = inst.asset->volumetricCloud;
                const AlphaMode drawMode = cloud || mat->factors.transmission > 0.0f ? AlphaMode::Blend : mat->factors.alphaMode;
                PipelineKey key = key_for(drawMode, mat->factors.doubleSided, skinDraw);
                const MaterialShader shading = cloud ? MaterialShader::Basic : material_shader(*mat);
                key.fragment = material_fragment(shading, false, false);
                if (glassOn && shading != MaterialShader::Basic && mat->factors.transmission > 0.0f && !inst.cameraOverride)
                    key.depthWrite = true;   // o vidro já desenha o que está atrás dele
                // Vidro maciço de uma forma pronta ("mostrar interior" automático): a face de
                // fora já desvia a luz pelo sólido inteiro. A de dentro, desenhada junto,
                // aparecia em pedaços através dela. Só com a câmera fora do objeto.
                if (key.depthWrite && drawMode == AlphaMode::Blend && inst.doubleSided
                    && lobe(mat->factors, MaterialLobe::Thickness) > 0.0f
                    && !(materialIndex >= 0 && static_cast<usize>(materialIndex) < inst.asset->materials.size()
                         && inst.asset->materials[static_cast<usize>(materialIndex)].doubleSided)) {
                    const f32 grow = std::max({Vec3{world.col[0].x, world.col[0].y, world.col[0].z}.length(),
                                               Vec3{world.col[1].x, world.col[1].y, world.col[1].z}.length(),
                                               Vec3{world.col[2].x, world.col[2].y, world.col[2].z}.length()});
                    if (viewFromLocal.transform_point(inst.asset->bounds.center()).length() > inst.asset->bounds.extent().length() * 0.5f * grow)
                        key.cull = CullMode::Back;
                }
                if (cloud) {
                    key.vertex = ShaderId::scene3d_cloud_vert;
                    key.fragment = ShaderId::scene3d_cloud_frag;
                    // The exit face stays rasterizable when the camera is
                    // inside the volume or its near plane clips the entry.
                    key.cull = CullMode::Front;
                }
                // A reflected node/parent reverses winding without changing
                // which authored surface is its front face.
                if (mirrored && (cloud || !mat->factors.doubleSided)) key.frontFaceCCW = false;
                if (!lastColorPipeline.valid() || !(key == lastColorKey)) {
                    const auto pipe = shaders_->pipeline(key);
                    if (!pipe.ok()) { mark_incomplete(__FILE__, __LINE__); continue; }
                    lastColorKey = key;
                    lastColorPipeline = *pipe;
                }
                if (!instanceEnv) instanceEnv = env_of(inst);
                const EnvSlot* env = instanceEnv;
                const SceneBlock* blk = block_for(mat, env);
                if (blk && shading != MaterialShader::Basic)
                    blk = block_sized(blk, inst, world, glassOn && mat->factors.transmission > 0.0f && !inst.cameraOverride);
                if (!blk) { mark_incomplete(__FILE__, __LINE__); continue; }
                if (inst.cameraOverride) {
                    if (auto found = sampleBlocks.find(blk)) blk = *found;
                    else {
                        auto* sampled = arena.alloc_array<SceneBlock>(1);
                        if (!sampled) { mark_incomplete(__FILE__, __LINE__); continue; }
                        *sampled = *blk;
                        sampled->viewProj = inst.sampleViewProj;
                        sampled->cameraPos = Vec4{inst.sampleCameraPosition, blk->cameraPos.w};
                        sampleBlocks.emplace(blk, sampled);
                        blk = sampled;
                    }
                }
                Draw d{};
                d.model = gm;
                d.prim = &p;
                d.material = mat;
                d.block = blk;
                d.env = env;
                d.push.model = world;
                if (!normalReady) { normal_matrix(world, normalCols); normalReady = true; }
                std::copy(std::begin(normalCols), std::end(normalCols), std::begin(d.push.normalCol));
                if (cloud) {
                    // Each cloud step also evaluates three density samples for
                    // lighting. Follow the preview budget without an added floor.
                    d.push.normalCol[0].w = lodHysteresis_
                        ? static_cast<f32>(std::clamp(volumetricSteps_, 16u, 32u)) : 48.0f;
                    d.push.normalCol[1].w = frame.camera.orthographic ? 1.0f : 0.0f;
                    d.push.normalCol[2].w = passMrt_ ? 1.0f : 0.0f;
                }
                d.skinned = skinDraw;
                d.morph = mj != nullptr;
                if (mj) {
                    d.morphPos = mj->posOffset;
                    d.morphShade = mj->shadeOffset;
                }
                if (skinDraw) {
                    d.push.normalCol[0].w = static_cast<f32>(instJointBase[instIndex]
                                                             + inst.pose().skinJointOffset[static_cast<usize>(skinIndex)]);
                }
                d.pipeline = lastColorPipeline;
                d.instanceCount = 1;
                if (skinDraw || d.morph) { d.firstIndex = p.firstIndex; d.indexCount = p.indexCount; }
                else {
                    const u64 lodKey = (inst.layerKey * 0x9E3779B97F4A7C15ull) ^ (static_cast<u64>(n) << 20) ^ static_cast<u64>(primIndex)
                                       ^ (static_cast<u64>(inst.replicaIndex) * 0x85EBCA77C2B2AE63ull)
                                     ^ (static_cast<u64>(instIndex) << 44);
                    // An editable quadrant or cap is only a fraction of the
                    // round silhouette. Use the full shape's size so close-up
                    // parts keep their smooth reflection and matching detail.
                    const Aabb& sizeBounds = inst.asset->shapeParts && inst.asset->bounds.valid()
                        ? inst.asset->bounds : p.bounds;
                    pick_lod(p, sizeBounds, world, viewFromLocal, lodKey, d.firstIndex, d.indexCount);
                }
                d.viewDepth = viewFromLocal.transform_point(p.bounds.center()).z;
                d.materialIndex = materialIndex;
                d.advanced = shading != MaterialShader::Basic;
                if (!skinDraw && !d.morph) d.box = p.bounds.transformed(world);
                // 1.2.0 F2: fora da tela = só a sonda (lista à parte, só opacos).
                if (offscreen) {
                    if (drawMode != AlphaMode::Blend && !mat->factors.holdout) rtOffscreen.push_back(d);
                    continue;
                }
                // 1.2.0 F2: o mesmo desenho no pbr_rt.frag. Objeto com ambiente
                // PRÓPRIO (v22) fica no de sempre: a sonda é do ambiente do grupo.
                if (rtOn && !cloud && !inst.ownEnvironment) {
                    PipelineKey rkey = key;
                    const bool advancedRt = frame.post.rayTracingVersion >= 1u;
                    rkey.fragment = material_fragment(shading, true, advancedRt);
                    if (!lastRtTried || !(rkey == lastRtKey)) {
                        const auto pipe = shaders_->pipeline(rkey);
                        lastRtKey = rkey;
                        lastRtTried = true;
                        lastRtPipeline = pipe.ok() ? *pipe : PipelineHandle{};
                    }
                    if (lastRtPipeline.valid()) {
                        d.basePipeline = d.pipeline;
                        d.pipeline = lastRtPipeline;
                        d.rt = true;
                        d.advanced = d.advanced || advancedRt;
                    }
                }
                if (velocityOn && drawMode != AlphaMode::Blend && mat->factors.toon != 2) {
                    PipelineKey vkey = velocity_key(skinDraw, mat->factors.doubleSided, key.frontFaceCCW);
                    auto vpipe = shaders_->pipeline(vkey);
                    auto* vb = arena.alloc_array<VelocityBlock>(1);
                    if (!vpipe.ok() || !vb) mark_incomplete(__FILE__, __LINE__);
                    else {
                        // Clip ← cena do modelo; o nó entra à direita (a skin
                        // já está no espaço da cena do modelo).
                        const Mat4 nodeLocal = skinnedNode ? Mat4::identity()
                            : (n < inst.pose().nodeWorld.size() ? inst.pose().nodeWorld[n] : Mat4::identity());
                        const Material& m = mat->factors;
                        const bool cut = m.alphaMode == AlphaMode::Mask;
                        *vb = VelocityBlock{clipFromLocal, m.baseColor,
                            Vec4{m.alphaCutoff, cut ? 1.0f : 0.0f, d.push.normalCol[0].w, m.baseColorTex.texCoord == 1 ? 1.0f : 0.0f},
                            Vec4{m.baseColorTex.offset.x, m.baseColorTex.offset.y, m.baseColorTex.scale.x, m.baseColorTex.scale.y},
                            Vec4{m.baseColorTex.rotation, cut && mat->tex[0].valid() ? 1.0f : 0.0f,
                                 static_cast<f32>(width) * 0.5f, static_cast<f32>(height) * 0.5f},
                            Vec4{velocityLimit, 0, 0, 0}};
                        VelocityDraw v{};
                        v.model = gm;
                        v.prim = &p;
                        v.push.begin = inst.velocity ? inst.velocityBegin * nodeLocal : clipFromLocal;
                        v.push.end = inst.velocity ? inst.velocityEnd * nodeLocal : clipFromLocal;
                        v.block = vb;
                        v.pipeline = *vpipe;
                        v.base = mat->tex[0].valid() ? mat->tex[0] : white_;
                        v.sampler = mat->tex[0].valid() && mat->samp[0].valid() ? mat->samp[0] : velocitySampler;
                        v.skinned = skinDraw;
                        v.morph = d.morph;
                        v.morphPos = d.morph ? d.morphPos : 0;
                        v.morphShade = d.morph ? d.morphShade : 0;
                        v.firstIndex = d.firstIndex;
                        v.indexCount = d.indexCount;
                        velocityDraws.push_back(v);
                    }
                }
                if (cloudKit) {
                    // NUVEM 3D (Cloud3D.hpp): um desenho por sub-nuvem, cada
                    // um com a sua caixa e o seu bloco (forma, luz, qualidade).
                    cloud3d::build_draws(*inst.cloud, !lodHysteresis_, cloudDraws);
                    for (const cloud3d::Draw& c : cloudDraws) {
                        auto* kit = arena.alloc_array<SceneBlock>(1);
                        if (!kit) { mark_incomplete(__FILE__, __LINE__); break; }
                        *kit = *blk;
                        kit->emissive = c.head;
                        std::memcpy(&kit->alpha, c.data.data(), sizeof(Vec4) * cloud3d::kBlockVec4);
                        Draw sub = d;
                        sub.block = kit;
                        sub.push.model = world * c.local;
                        Vec4 cols[3]{};
                        normal_matrix(sub.push.model, cols);
                        for (u32 k = 0; k < 3; ++k)
                            sub.push.normalCol[k] = Vec4{cols[k].x, cols[k].y, cols[k].z, d.push.normalCol[k].w};
                        sub.viewDepth = viewFromLocal.transform_point(c.center).z;
                        blended.push_back(sub);
                        ++stats_.visiblePrimitives;
                        stats_.triangles += d.indexCount / 3;
                    }
                    continue;
                }
                (drawMode == AlphaMode::Blend ? blended : opaque).push_back(d);
                ++stats_.visiblePrimitives;
                stats_.triangles += d.indexCount / 3;
            }
        }
    }
    // Coplanar depth ties need a deterministic material order even when a
    // model is imported again or GPU/material addresses change. Preserve the
    // authored instance/node/primitive order within each pipeline/index pair.
    const auto opaqueOrder = [](const Draw& a, const Draw& b) {
        return std::tie(a.pipeline.id, a.materialIndex) < std::tie(b.pipeline.id, b.materialIndex);
    };
    if (!std::is_sorted(opaque.begin(), opaque.end(), opaqueOrder))
        std::stable_sort(opaque.begin(), opaque.end(), opaqueOrder);
    front_to_back(opaque);
    std::stable_sort(blended.begin(), blended.end(), [](const Draw& a, const Draw& b) { return a.viewDepth > b.viewDepth; });
    // Vidro com o fundo da tela: grava profundidade e já mostra o que está atrás;
    // da frente para trás, a face de fora ganha das de dentro (e poupa sombreamento).
    for (auto i = blended.begin(); i != blended.end();) {
        const auto refracts = [](const Draw& d) { return d.advanced && d.block->glass.y > 0.5f; };
        const auto end = std::find_if_not(i, blended.end(), refracts);
        std::reverse(i, end);
        i = end == blended.end() ? end : std::next(end);
    }

    // 0.4.6: o pré-passe de profundidade (AO/neblina) desenha cada objeto com
    // a SUA matriz (clip ← local no push); as instâncias juntadas abaixo têm a
    // matriz no SSBO e o pré-passe não as veria. Fica a lista de antes.
    std::vector<Draw> depthPrepass;
    // 0.5.4: o contorno do Cartoon (toon 2) guarda a largura em metal/rugosidade
    // e só existe no passe de cor — fora do pré-passe, do SSR e das sombras.
    if (ssrOn) ssrOn = std::any_of(opaque.begin(), opaque.end(), [](const Draw& d) {
        return d.material && !d.material->factors.holdout && d.material->factors.toon != 2 && d.material->factors.roughness < 0.65f;
    });
    if (aoOn || ssrOn || rtOn || (frame.post.fog && frame.post.fogDensity > 0.0f && passMrt_) || localTiles) {
        depthPrepass.reserve(opaque.size());
        for (const Draw& d : opaque) if (!d.material || d.material->factors.toon != 2) depthPrepass.push_back(d);
    }

    // --- Instancing (8E) ------------------------------------------------------
    // Objetos iguais (mesma malha, primitiva, LOD, material e pipeline; sem
    // skin) viram UM desenho com N instâncias. Morphs só se juntam quando
    // usam exatamente os mesmos fluxos deformados. As matrizes vão num
    // SSBO do quadro: duas mat4 por instância na cor (mundo + normais), uma na
    // sombra (luz ← local). Transparentes ficam fora: a ordem do blend é por
    // profundidade, desenho a desenho. O recorte por frustum já aconteceu —
    // instância fora da tela nem entra no grupo.
    BufferHandle instBuf{};
    if (instancing_ && (opaque.size() > 1 || shadowDraws.size() > 1)) {
        // Merge adjacent runs only. A/B/A at equal depth must stay A/B/A.
        const auto sameOpaque = [](const Draw& a, const Draw& b) {
            return !a.skinned && !b.skinned && a.model == b.model && a.prim == b.prim
                && a.material == b.material && a.block == b.block && a.pipeline.id == b.pipeline.id
                && a.firstIndex == b.firstIndex && a.indexCount == b.indexCount && a.morph == b.morph
                && (!a.morph || (a.morphPos == b.morphPos && a.morphShade == b.morphShade));
        };
        const auto sameShadow = [](const ShadowDraw& a, const ShadowDraw& b) {
            return !a.skinned && !b.skinned && a.model == b.model && a.prim == b.prim
                && a.cutout == b.cutout && a.pipeline.id == b.pipeline.id && a.morph == b.morph
                && (!a.morph || (a.morphPos == b.morphPos && a.morphShade == b.morphShade));
        };
        const auto forRuns = [](const auto& draws, const auto& equal, const auto& visit) {
            for (usize first = 0; first < draws.size();) {
                usize end = first + 1;
                while (end < draws.size() && equal(draws[first], draws[end])) ++end;
                visit(first, end);
                first = end;
            }
        };
        usize matrixCount = 0;
        forRuns(opaque, sameOpaque, [&](usize start, usize end) {
            if (end - start > 1) matrixCount += (end - start) * 2;
        });
        forRuns(shadowDraws, sameShadow, [&](usize start, usize end) {
            if (end - start > 1) matrixCount += end - start;
        });
        // Offsets travel as floats in the existing draw shader ABI.
        if (matrixCount > 0 && matrixCount <= (1u << 24)) {
            const BufferHandle buffer = take_upload(instPool_, matrixCount * sizeof(Mat4));
            void* mapping = nullptr;
            if (buffer.valid() && gpu_->map_buffer(buffer, mapping).ok() && mapping) {
                auto* matrices = static_cast<Mat4*>(mapping);
                usize offset = 0;
                usize kept = 0;
                // Write directly into the upload and compact in place. A
                // failed allocation/map leaves both original lists intact.
                forRuns(opaque, sameOpaque, [&](usize start, usize end) {
                    Draw draw = opaque[start];
                    if (end - start > 1) {
                        // A caixa do desenho juntado é a de todas as instâncias (sem uma, não se sabe).
                        for (usize i = start + 1; i < end && draw.box.valid(); ++i) {
                            if (opaque[i].box.valid()) { draw.box.add(opaque[i].box.min); draw.box.add(opaque[i].box.max); }
                            else draw.box = Aabb{};
                        }
                        draw.instanceCount = static_cast<u32>(end - start);
                        draw.push.normalCol[0].w = static_cast<f32>(offset + 1);
                        for (usize i = start; i < end; ++i) {
                            const auto& push = opaque[i].push;
                            matrices[offset++] = push.model;
                            Mat4 normals;
                            for (u32 c = 0; c < 3; ++c)
                                normals.col[c] = Vec4{push.normalCol[c].x, push.normalCol[c].y, push.normalCol[c].z, 0};
                            normals.col[3] = Vec4{};
                            matrices[offset++] = normals;
                        }
                        ++stats_.instancedDraws;
                    }
                    opaque[kept++] = draw;
                });
                opaque.resize(kept);
                kept = 0;
                forRuns(shadowDraws, sameShadow, [&](usize start, usize end) {
                    ShadowDraw draw = shadowDraws[start];
                    if (end - start > 1) {
                        draw.instanceCount = static_cast<u32>(end - start);
                        draw.push.normalCol[0].y = static_cast<f32>(offset + 1);
                        for (usize i = start; i < end; ++i) matrices[offset++] = shadowDraws[i].push.model;
                    }
                    shadowDraws[kept++] = draw;
                });
                shadowDraws.resize(kept);
                gpu_->unmap_buffer(buffer);
                instBuf = buffer;
            }
        }
    }

    if (!reuseShadow) {
        // Sem sombra: o passe só limpa o mapa 1×1 (nenhum desenho).
        const u32 n = static_cast<u32>(shadowDraws.size());
        ShadowDraw* sl = n ? arena.alloc_array<ShadowDraw>(n) : nullptr;
        if (n && !sl) return false;
        if (n) std::copy(shadowDraws.begin(), shadowDraws.end(), sl);
        stats_.shadowDrawCalls += n;
        struct SCap {
            ShadowDraw* draws;
            u32 count;
            BufferHandle joints;
            BufferHandle inst;
            BufferHandle morph;
        } scap{sl, n, joints, instBuf, morphBuf};
        const SamplerHandle cutoutSampler = shaders_->sampler(CommonSampler::LinearClamp);
        const u32 pass = graph.add_raster_pass_depth("3d-sombra", PassStage::Scene3D, FGTexture{}, LoadOp::DontCare, Vec4{}, shadowTex,
                                    LoadOp::Clear, true, 1.0f, [scap, white = white_, cutoutSampler](PassContext& pc) {
            CommandList& c = pc.cmds;
            PipelineHandle bound{};
            for (u32 i = 0; i < scap.count; ++i) {
                const ShadowDraw& d = scap.draws[i];
                if (!(d.pipeline == bound)) {
                    c.bind_pipeline(d.pipeline);
                    bound = d.pipeline;
                }
                if (d.skinned) c.bind_storage_buffer(scap.joints);
                else if (d.instanceCount > 1) c.bind_storage_buffer(scap.inst);
                c.bind_vertex_buffer(0, d.morph ? scap.morph : d.model->positions, d.morph ? d.morphPos : 0);
                if (d.cutout) bind_cutout(c, *d.cutout, white, cutoutSampler,
                    d.morph ? scap.morph : d.model->shading, d.morph ? d.morphShade : 0);
                if (d.skinned) c.bind_vertex_buffer(2, d.model->skin, d.morph ? static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex) : 0);
                c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                c.push_constants(&d.push, sizeof(MeshPush));
                c.draw_indexed(d.prim->indexCount, std::max(1u, d.instanceCount), d.prim->firstIndex, d.morph ? 0 : d.prim->vertexOffset, 0);
            }
        });
        if (exposureShadow && pass != kInvalidIndex && !incomplete()) {
            exposureShadow->source = &frame;
            exposureShadow->texture = shadowTex;
            exposureShadow->matrix = header.shadowMatrix;
            exposureShadow->params = header.shadowParams;
            exposureShadow->params2 = header.shadowParams2;
        }
    }

    // ===== OCLUSÃO AMBIENTE DE TELA (GTAO, 0.4.6) ================================
    // Profundidade dos opacos em MEIA resolução (os vértices da sombra, a
    // câmera da cena), a busca de horizonte (post/gtao.frag) e o desfoque
    // bilateral nas duas direções. O PBR lê o resultado no slot 10 e escurece
    // só a luz ambiente. Export = mais direções e passos que a prévia.
    // ===== SOMBRA DAS LUZES LOCAIS (0.4.6) =======================================
    // Um passe no atlas: para cada face (tile), os opacos com clip ← local da
    // face (Z comum, perspectiva de 90° no cubo / do cone no spot). Mesma
    // convenção de faces do pbr.frag (local_face). Quando desligado, o slot
    // de profundidade só precisa de um binding válido, sem um segundo mapa.
    FGTexture localAtlas = shadowTex;
    if (localTiles) {
        struct FaceDraw { const GpuModel* model; const GpuPrimitive* prim; const GpuMaterial* cutout;
                          MeshPush push; PipelineHandle pipeline;
                          bool skinned, morph; usize morphPos, morphShade; u32 firstIndex, indexCount, tile; };
        std::vector<FaceDraw> faceDraws;
        PipelineHandle facePipelines[2][2]{};
        if (!depthPrepass.empty()) {
            static const Vec3 kF[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            static const Vec3 kR[6] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
            static const Vec3 kU[6] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
            for (u32 s = 0; s < localCount; ++s) {
                const LocalShadow& ls = localShadows[s];
                const u32 faces = ls.spot ? 1u : 6u;
                for (u32 f = 0; f < faces; ++f) {
                    Vec3 F = kF[f], R = kR[f], U = kU[f];
                    if (ls.spot) {
                        F = ls.fwd;
                        const Vec3 upRef = std::fabs(F.y) > 0.95f ? Vec3{1, 0, 0} : Vec3{0, -1, 0};
                        R = upRef.cross(F).normalized();
                        U = F.cross(R);
                    }
                    const f32 inv = 1.0f / ls.tanHalf;
                    const f32 A = ls.farZ / (ls.farZ - ls.nearZ), B = -ls.farZ * ls.nearZ / (ls.farZ - ls.nearZ);
                    // Linhas: x = R/tan, y = U/tan, z = A·F + B, w = F (d = p − posição da luz).
                    auto row = [&](Vec3 v, f32 k, f32 add) {
                        return Vec4{v.x * k, v.y * k, v.z * k, -(v.x * ls.pos.x + v.y * ls.pos.y + v.z * ls.pos.z) * k + add};
                    };
                    const Vec4 r0 = row(R, inv, 0.0f), r1 = row(U, inv, 0.0f), r2 = row(F, A, B), r3 = row(F, 1.0f, 0.0f);
                    Mat4 face;
                    face.col[0] = Vec4{r0.x, r1.x, r2.x, r3.x};
                    face.col[1] = Vec4{r0.y, r1.y, r2.y, r3.y};
                    face.col[2] = Vec4{r0.z, r1.z, r2.z, r3.z};
                    face.col[3] = Vec4{r0.w, r1.w, r2.w, r3.w};
                    for (const Draw& d : depthPrepass) {
                        if (d.instanceCount > 1) continue;
                        const Mat4 clipFromLocal = face * d.push.model;
                        // Bind-pose bounds are not conservative for deformation.
                        if (!d.skinned && !d.morph && outside_shadow_face(clipFromLocal, d.prim->bounds)) continue;
                        FaceDraw fd{};
                        fd.model = d.model; fd.prim = d.prim;
                        fd.push.model = clipFromLocal;
                        fd.push.normalCol[0] = Vec4{d.skinned ? d.push.normalCol[0].w : 0.0f, 0, 0, 0};
                        fd.cutout = cutout_material(d.material);
                        auto& pipe = facePipelines[d.skinned][fd.cutout != nullptr];
                        if (!pipe.valid()) {
                            const auto found = shaders_->pipeline(shadow_key(d.skinned, fd.cutout != nullptr));
                            if (!found.ok()) { mark_incomplete(__FILE__, __LINE__); continue; }
                            pipe = *found;
                        }
                        fd.pipeline = pipe;
                        fd.skinned = d.skinned; fd.morph = d.morph; fd.morphPos = d.morphPos;
                        fd.morphShade = d.morphShade;
                        fd.firstIndex = d.firstIndex; fd.indexCount = d.indexCount;
                        fd.tile = ls.firstTile + f;
                        faceDraws.push_back(fd);
                    }
                }
            }
        }
        const u32 n = static_cast<u32>(faceDraws.size());
        FaceDraw* list = n ? arena.alloc_array<FaceDraw>(n) : nullptr;
        if (n && !list) return false;
        if (n) std::copy(faceDraws.begin(), faceDraws.end(), list);
        stats_.shadowDrawCalls += n;
        TextureDesc ad;
        ad.width = n ? localCols * localTile : 1u;
        ad.height = n ? localRows * localTile : 1u;
        ad.format = SurfaceFormat::Depth32F;
        ad.sampled = true;
        ad.renderTarget = true;
        localAtlas = graph.create_texture("3d-sombra-local", ad);
        struct LCap { FaceDraw* draws; u32 count; BufferHandle joints, morph; u32 tilePx, cols; } lcap{list, list ? n : 0u, joints, morphBuf, localTile, localCols};
        const SamplerHandle cutoutSampler = shaders_->sampler(CommonSampler::LinearClamp);
        graph.add_raster_pass_depth("3d-sombra-local", PassStage::Scene3D, FGTexture{}, LoadOp::DontCare, Vec4{}, localAtlas,
                                    LoadOp::Clear, true, 1.0f, [lcap, white = white_, cutoutSampler](PassContext& pc) {
            CommandList& c = pc.cmds;
            PipelineHandle bound{};
            u32 tile = ~0u;
            for (u32 i = 0; i < lcap.count; ++i) {
                const FaceDraw& d = lcap.draws[i];
                if (d.tile != tile) {
                    tile = d.tile;
                    c.set_viewport(static_cast<f32>((tile % lcap.cols) * lcap.tilePx), static_cast<f32>((tile / lcap.cols) * lcap.tilePx),
                                   static_cast<f32>(lcap.tilePx), static_cast<f32>(lcap.tilePx));
                }
                if (!(d.pipeline == bound)) { c.bind_pipeline(d.pipeline); bound = d.pipeline; }
                if (d.skinned) c.bind_storage_buffer(lcap.joints);
                c.bind_vertex_buffer(0, d.morph ? lcap.morph : d.model->positions, d.morph ? d.morphPos : 0);
                if (d.cutout) bind_cutout(c, *d.cutout, white, cutoutSampler,
                    d.morph ? lcap.morph : d.model->shading, d.morph ? d.morphShade : 0);
                if (d.skinned) c.bind_vertex_buffer(2, d.model->skin, d.morph ? static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex) : 0);
                c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                c.push_constants(&d.push, sizeof(MeshPush));
                c.draw_indexed(d.indexCount, 1, d.firstIndex, d.morph ? 0 : d.prim->vertexOffset, 0);
            }
        });
    }

    FGTexture aoTex{}, viewDepth{}, materialTex{};
    // 0.4.6: a neblina volumétrica usa a MESMA profundidade de meia resolução.
    const bool fogOn = frame.post.fog && frame.post.fogDensity > 0.0f && passMrt_;
    f32 farthest = 0.0f;
    for (const Draw& d : depthPrepass) farthest = std::max(farthest, std::fabs(d.viewDepth));
    const auto gathers = [](const Draw& d) { return d.rt && d.advanced; };
    const bool gatherOn = rtOn && (std::any_of(opaque.begin(), opaque.end(), gathers) || std::any_of(blended.begin(), blended.end(), gathers));
    if ((aoOn || fogOn || ssrOn || gatherOn) && !depthPrepass.empty()) {
        // 1.2.0 F2: com o traçado, a AO de frestas e cantos sempre em meia resolução.
        const u32 divisor = lodHysteresis_ && !rtOn ? screenEffectDiv_ : 2u;
        const u32 aw = std::max(1u, width / divisor), ah = std::max(1u, height / divisor);
        auto depthStatic = shaders_->pipeline(ao_depth_key(false));
        auto depthSkinned = shaders_->pipeline(ao_depth_key(true));
        if (ssrOn) {
            auto ms = shaders_->pipeline(ssr_material_key(false));
            auto mk = shaders_->pipeline(ssr_material_key(true));
            if (ms.ok() && mk.ok()) { depthStatic = ms; depthSkinned = mk; }
            else { ssrOn = false; mark_incomplete(__FILE__, __LINE__); }
        }
        auto gtaoPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_gtao_frag, SurfaceFormat::RG8));
        auto blurPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_gtao_blur_frag, SurfaceFormat::RG8));
        Mat4 invProj = Mat4::identity();
        const bool invertible = rig::inverse(proj, invProj);
        struct AoDraw {
            const GpuModel* model;
            const GpuPrimitive* prim;
            const GpuMaterial* cutout;
            MeshPush push;
            PipelineHandle pipeline;
            bool skinned;
            bool morph;
            usize morphPos;
            usize morphShade;
            u32 firstIndex, indexCount;
        };
        AoDraw* aoDraws = arena.alloc_array<AoDraw>(depthPrepass.size());
        if (!depthStatic.ok() || !depthSkinned.ok() || !gtaoPipe.ok() || !blurPipe.ok() || !invertible || !aoDraws) {
            mark_incomplete(__FILE__, __LINE__);
        } else {
            u32 aoCount = 0;
            for (const Draw& d : depthPrepass) {
                if (d.instanceCount > 1) continue;
                AoDraw a{};
                a.model = d.model;
                a.prim = d.prim;
                a.push.model = viewProj * d.push.model;   // clip ← local (a câmera da cena)
                a.push.normalCol[0] = Vec4{d.skinned ? d.push.normalCol[0].w : 0.0f, 0.0f,
                                           // Recorte: o reflexo dele sai no grupo em que ele aparece.
                                           d.material && !d.material->factors.holdout ? d.material->factors.roughness : 1.0f,
                                           d.material ? d.material->factors.metallic : 0.0f};
                a.cutout = cutout_material(d.material);
                if (a.cutout) {
                    const auto pipe = shaders_->pipeline(ssrOn ? ssr_material_key(d.skinned, true) : ao_depth_key(d.skinned, true));
                    if (!pipe.ok()) { mark_incomplete(__FILE__, __LINE__); continue; }
                    a.pipeline = *pipe;
                } else {
                    a.pipeline = d.skinned ? *depthSkinned : *depthStatic;
                }
                a.skinned = d.skinned;
                a.morph = d.morph;
                a.morphPos = d.morphPos;
                a.morphShade = d.morphShade;
                a.firstIndex = d.firstIndex;
                a.indexCount = d.indexCount;
                aoDraws[aoCount++] = a;
            }
            if (aoCount) {
                TextureDesc dd2;
                dd2.width = aw;
                dd2.height = ah;
                dd2.format = SurfaceFormat::Depth32F;
                dd2.sampled = true;
                dd2.renderTarget = true;
                const FGTexture aoDepth = graph.create_texture("3d-ao-prof", dd2);
                if (ssrOn) {
                    TextureDesc md;
                    md.width = aw;
                    md.height = ah;
                    md.format = SurfaceFormat::RGBA8;
                    md.sampled = true;
                    md.renderTarget = true;
                    materialTex = graph.create_texture("3d-ssr-material", md);
                }
                struct DCap { AoDraw* draws; u32 count; BufferHandle joints; BufferHandle morph; } dcap{aoDraws, aoCount, joints, morphBuf};
                const SamplerHandle cutoutSampler = shaders_->sampler(CommonSampler::LinearClamp);
                graph.add_raster_pass_depth("3d-ao-prof", PassStage::Scene3D, materialTex, LoadOp::Clear, Vec4{1.0f, 0.0f, 0.0f, 0.0f}, aoDepth,
                                            LoadOp::Clear, true, 0.0f, [dcap, white = white_, cutoutSampler](PassContext& pc) {
                    CommandList& c = pc.cmds;
                    PipelineHandle bound{};
                    for (u32 i = 0; i < dcap.count; ++i) {
                        const AoDraw& d = dcap.draws[i];
                        if (!(d.pipeline == bound)) { c.bind_pipeline(d.pipeline); bound = d.pipeline; }
                        if (d.skinned) c.bind_storage_buffer(dcap.joints);
                        c.bind_vertex_buffer(0, d.morph ? dcap.morph : d.model->positions, d.morph ? d.morphPos : 0);
                        if (d.cutout) bind_cutout(c, *d.cutout, white, cutoutSampler,
                            d.morph ? dcap.morph : d.model->shading, d.morph ? d.morphShade : 0);
                        if (d.skinned) c.bind_vertex_buffer(2, d.model->skin, d.morph ? static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex) : 0);
                        c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                        c.push_constants(&d.push, sizeof(MeshPush));
                        c.draw_indexed(d.indexCount, 1, d.firstIndex, d.morph ? 0 : d.prim->vertexOffset, 0);
                    }
                });
                viewDepth = aoDepth;
                if (aoOn) {
                TextureDesc ad;
                ad.width = aw;
                ad.height = ah;
                ad.format = SurfaceFormat::RG8;   // R = oclusão, G = sombra de contato
                ad.sampled = true;
                ad.renderTarget = true;
                const FGTexture aoRaw = graph.create_texture("3d-ao", ad);
                const FGTexture aoTmp = graph.create_texture("3d-ao-desfoque", ad);
                aoTex = graph.create_texture("3d-ao-final", ad);
                struct AoParams { Mat4 invProj; Vec4 texel; Vec4 cfg; Vec4 extra; Mat4 proj; Vec4 sun; } ap{};
                ap.invProj = invProj;
                ap.texel = Vec4{1.0f / static_cast<f32>(aw), 1.0f / static_cast<f32>(ah), static_cast<f32>(aw), static_cast<f32>(ah)};
                // Raio e força vêm da composição (padrão 7% da altura, expoente 1,6).
                ap.cfg = Vec4{frame.post.aoRadius, 1.6f * frame.post.aoStrength, static_cast<f32>(aoDirs), static_cast<f32>(aoStepCount)};
                ap.extra = Vec4{0.5f, 0.0f, frame.post.contactShadowStrength, 0.0f};
                ap.proj = proj;
                if (contactSun >= 0) {
                    const Vec4 d = header.lightPos[static_cast<u32>(contactSun)];
                    const Vec4 toSun = frame.camera.view * Vec4{d.x, d.y, d.z, 0.0f};
                    ap.sun = Vec4{toSun.x, toSun.y, toSun.z, aoDirs >= 4 ? 10.0f : (aoDirs >= 2 ? 6.0f : 4.0f)};
                }
                const u64 nearest = shaders_->sampler(CommonSampler::NearestClamp).id;
                const u64 linear = shaders_->sampler(CommonSampler::LinearClamp).id;
                struct GCap { PipelineHandle p; FGTexture src; u64 sampler; AoParams u; } gcap{*gtaoPipe, aoDepth, nearest, ap};
                const u32 gpass = graph.add_raster_pass("3d-ao", PassStage::Scene3D, aoRaw, LoadOp::DontCare, Vec4{},
                                                        [gcap](PassContext& pc) {
                    pc.cmds.bind_pipeline(gcap.p);
                    pc.cmds.bind_texture(0, pc.texture(gcap.src), SamplerHandle{gcap.sampler});
                    pc.cmds.set_uniforms(&gcap.u, sizeof(gcap.u));
                    pc.cmds.draw(3);
                });
                graph.read(gpass, aoDepth);
                struct BCap { PipelineHandle p; FGTexture src, depth; u64 sampler, nearest; Vec4 u; };
                const BCap hcap{*blurPipe, aoRaw, aoDepth, linear, nearest, Vec4{ap.texel.x, 0.0f, 8.0f, 0.0f}};
                const BCap vcap{*blurPipe, aoTmp, aoDepth, linear, nearest, Vec4{0.0f, ap.texel.y, 8.0f, 0.0f}};
                const BCap caps[2] = {hcap, vcap};
                const FGTexture dsts[2] = {aoTmp, aoTex};
                for (u32 b = 0; b < 2; ++b) {
                    const BCap cap = caps[b];
                    const FGTexture dst = dsts[b];
                    const u32 bpass = graph.add_raster_pass("3d-ao-desfoque", PassStage::Scene3D, dst, LoadOp::DontCare, Vec4{},
                                                            [cap](PassContext& pc) {
                        pc.cmds.bind_pipeline(cap.p);
                        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                        pc.cmds.bind_texture(1, pc.texture(cap.depth), SamplerHandle{cap.nearest});
                        pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
                        pc.cmds.draw(3);
                    });
                    graph.read(bpass, cap.src);
                    graph.read(bpass, cap.depth);
                }
                stats_.ambientOcclusion = true;
                }
            }
        }
    }

    const u32 total = static_cast<u32>(opaque.size() + blended.size());
    Draw* list = total ? arena.alloc_array<Draw>(total) : nullptr;
    if (total && !list) return false;
    // Planos (camadas 2D na cena): depois dos opacos, do mais longe para o
    // mais perto, antes dos modelos transparentes.
    u32 planeCount = 0;
    ScenePlane* planeList = nullptr;
    PipelineHandle planePipe{}, planeBlendPipe{}, tilePlanePipe{}, tilePlaneBlendPipe{}, volumePipe{}, volumeBlendPipe{};
    PipelineHandle shatterPipe{}, shatterBlendPipe{}, reliefPipe{}, reliefBlendPipe{};
    if (planes && !planes->empty()) {
        auto opaquePlane = plane_key();
        auto translucentPlane = plane_key(true);
        // Keep both raster pipelines on the same depth path. A Vulkan driver
        // can lose the sampled depth when they mix explicit and implicit depth.
        if (depthOut) opaquePlane.fragment = translucentPlane.fragment = ShaderId::scene3d_plane_sampled_depth_frag;
        auto pp = shaders_->pipeline(opaquePlane);
        auto blend = shaders_->pipeline(translucentPlane);
        const bool hasPeriodic = std::any_of(planes->begin(), planes->end(), [](const ScenePlane& plane) { return plane.periodic.count != 0; });
        if (hasPeriodic) {
            auto tile = shaders_->pipeline(plane_key(false, true));
            auto tileBlend = shaders_->pipeline(plane_key(true, true));
            if (!tile.ok() || !tileBlend.ok()) { incomplete_ = true; return false; }
            tilePlanePipe = *tile; tilePlaneBlendPipe = *tileBlend;
        }
        const bool hasVolume=std::any_of(planes->begin(),planes->end(),[](const ScenePlane& p){return p.extrusion.count!=0;});
        if(hasVolume) {
            auto solid=shaders_->pipeline(plane_key(false,false,true));
            auto transparent=shaders_->pipeline(plane_key(true,false,true));
            if(!solid.ok()||!transparent.ok()){incomplete_=true;return false;}
            volumePipe=*solid;volumeBlendPipe=*transparent;
        }
        const bool hasShatter=std::any_of(planes->begin(),planes->end(),[](const ScenePlane& p){return p.shatter.pieces!=0;});
        if(hasShatter) {
            auto opaqueShatter = plane_key(false, false, false, true);
            auto translucentShatter = plane_key(true, false, false, true);
            if (depthOut) opaqueShatter.fragment = translucentShatter.fragment = ShaderId::scene3d_shatter_sampled_depth_frag;
            auto solid=shaders_->pipeline(opaqueShatter);
            auto transparent=shaders_->pipeline(translucentShatter);
            if(!solid.ok()||!transparent.ok()){incomplete_=true;return false;}
            shatterPipe=*solid;shatterBlendPipe=*transparent;
        }
        const bool hasRelief=std::any_of(planes->begin(),planes->end(),[](const ScenePlane& p){return p.relief.cells!=0;});
        if(hasRelief) {
            auto opaqueRelief = plane_key(false, false, false, false, true);
            auto translucentRelief = plane_key(true, false, false, false, true);
            if (depthOut) opaqueRelief.fragment = translucentRelief.fragment = ShaderId::scene3d_depth_relief_sampled_depth_frag;
            auto solid=shaders_->pipeline(opaqueRelief);
            auto transparent=shaders_->pipeline(translucentRelief);
            if(!solid.ok()||!transparent.ok()){incomplete_=true;return false;}
            reliefPipe=*solid;reliefBlendPipe=*transparent;
        }
        if (!pp.ok() || !blend.ok()) mark_incomplete(__FILE__, __LINE__);
        if (pp.ok() && blend.ok()) {
            planePipe = *pp;
            planeBlendPipe = *blend;
            planeCount = static_cast<u32>(planes->size());
            planeList = arena.alloc_array<ScenePlane>(planeCount);
            if (!planeList) return false;
            for (u32 i = 0; i < planeCount; ++i) {
                planeList[i] = (*planes)[i];
                if(planeList[i].extrusion.count && !raster_extrude::update_projection(planeList[i].extrusion,planeList[i].clipFromLayer,viewProj,&planeList[i].light.worldFromLayer)) {
                    incomplete_=true;return false;
                }
                // A face vista é a iluminada: a câmera DESTE (sub)quadro.
                PlaneLightBlock& lb = planeList[i].light;
                lb.cameraPos = Vec4{frame.camera.position.x, frame.camera.position.y, frame.camera.position.z, lb.cameraPos.w};
            }
            std::sort(planeList, planeList + planeCount, [](const ScenePlane& a, const ScenePlane& b) { return a.viewDepth > b.viewDepth; });
        }
    }
    // Partículas 3D (8.2): por último, com o depth de tudo o que é sólido.
    SceneParticleDraw* partList = nullptr;
    if (particles && particleCount) {
        partList = arena.alloc_array<SceneParticleDraw>(particleCount);
        if (!partList) return false;
        for (u32 i = 0; i < particleCount; ++i) {
            partList[i] = particles[i];
            // O pipeline da partícula tem de casar com o passe: amostras e MRT.
            PipelineKey k = particles[i].key;
            if (k.fragment == ShaderId::Count) continue;
            k.sampleCount = static_cast<u8>(passSamples_);
            k.hasColor1 = passMrt_;
            if (auto pp = shaders_->pipeline(k); pp.ok()) partList[i].pipeline = *pp;
            else { mark_incomplete(__FILE__, __LINE__); return false; }
        }
    }
    const u32 opaqueCount = static_cast<u32>(opaque.size());
    for (usize i = 0; i < opaque.size(); ++i) list[i] = opaque[i];
    for (usize i = 0; i < blended.size(); ++i) list[opaque.size() + i] = blended[i];
    stats_.drawCalls += total;

    struct Cap {
        Draw* draws;
        u32 count;
        TextureHandle white, flatNormal, irradiance, prefiltered, brdf;
        SamplerHandle cubeSampler;
        u64 linearSampler;
        u64 clampSampler;
        BufferHandle joints;
        FGTexture shadow;
        u64 nearestSampler;
        u64 compareSampler;
        BufferHandle morph;
        BufferHandle inst;
        ScenePlane* planes;
        u32 planeCount;
        u32 opaqueCount;
        PipelineHandle planePipe, planeBlendPipe, tilePlanePipe, tilePlaneBlendPipe, volumePipe, volumeBlendPipe;
        SceneParticleDraw* parts;
        u32 partCount;
        EnvSlot sceneEnv;             ///< o ambiente do grupo (d.env nulo)
        PipelineHandle shatterPipe, shatterBlendPipe;
        FGTexture ao;                 ///< 0.4.6 GTAO (inválida = branco, sem AO)
        FGTexture localShadow;        ///< 0.4.6 atlas das luzes locais
        PipelineHandle reliefPipe, reliefBlendPipe;   ///< 1.1.6 Relevo 3D (IA)
        FGTexture probe;              ///< 1.2.0 F2: a sonda do traçado (desenhos `rt`)
        FGTexture bounce;             ///< luz rebatida em meia resolução (slot 7 dos avançados com traçado)
        FGTexture behindGlass;        ///< fundo do vidro em níveis (slot 7 do vidro)
    } cap{list, total, white_, flatNormal_, ibl ? irradiance_ : envCube_, ibl ? prefiltered_ : envCube_,
          ibl ? iblLut_ : brdfLut_, cubeSampler_, shaders_->sampler(CommonSampler::LinearRepeat).id,
          shaders_->sampler(CommonSampler::LinearClamp).id, joints, shadowTex,
          shaders_->sampler(CommonSampler::NearestClamp).id, shaders_->sampler(CommonSampler::ShadowCompare).id, morphBuf, instBuf, planeList, planeCount, opaqueCount, planePipe, planeBlendPipe, tilePlanePipe, tilePlaneBlendPipe,
          volumePipe,volumeBlendPipe,partList, partList ? particleCount : 0u, envSlots[0], shatterPipe, shatterBlendPipe, aoTex, localAtlas, reliefPipe, reliefBlendPipe,
          FGTexture{}};

    // ===== CHÃO DO GRUPO 3D (Ground.cpp) =========================================
    // Reflexo planar (os opacos espelhados, 1 amostra) e sombra de contato
    // (profundidade vista de baixo) em passes próprios ANTES do principal; o
    // plano é desenhado no principal depois dos opacos (`draw_ground`).
    GroundDraw groundDraw{};
    const auto groundKey = [this](const Draw& d) {
        const GpuMaterial& m = *d.material;
        PipelineKey k = key_for(m.factors.alphaMode == AlphaMode::Mask ? AlphaMode::Mask : AlphaMode::Opaque,
                                m.factors.doubleSided, d.skinned);
        const Mat4& w = d.push.model;
        const Vec3 x{w.col[0].x, w.col[0].y, w.col[0].z}, y{w.col[1].x, w.col[1].y, w.col[1].z},
                   z{w.col[2].x, w.col[2].y, w.col[2].z};
        if (x.dot(y.cross(z)) < 0.0f && !m.factors.doubleSided) k.frontFaceCCW = false;
        k.fragment = material_fragment(material_shader(m), false, false);
        return k;
    };
    if (frame.floor.mode != 0 && passMrt_) {
        GroundInputs gi;
        gi.frame = &frame;
        gi.models = std::span<const GpuModel* const>{instanceModels, frame.instances.size()};
        gi.header = &header;
        gi.viewProj = viewProj;
        gi.width = width;
        gi.height = height;
        gi.samples = passSamples_;
        gi.exportQuality = !lodHysteresis_;       // export/captura: sem histerese de LOD
        gi.lowTier = frame.post.quality == 1u;    // BAIXO: sem reflexo planar
        // 0.4.1 (Reflective Floor): o reflexo mostra tudo — transparentes e camadas 2D 3D.
        gi.reflectCount = total;
        gi.planes = planeList;
        gi.planeCount = planeCount;
        if (planeCount > 0) {
            auto rp = shaders_->pipeline(ground_reflection_key(plane_key(false, false, false, false)));
            auto rb = shaders_->pipeline(ground_reflection_key(plane_key(true, false, false, false)));
            if (rp.ok() && rb.ok()) { gi.planePipe = *rp; gi.planeBlendPipe = *rb; }
        }
        gi.white = white_;
        gi.black = black_;
        gi.mesh.white = white_;
        gi.mesh.flatNormal = flatNormal_;
        gi.mesh.irradiance = cap.irradiance;
        gi.mesh.prefiltered = cap.prefiltered;
        gi.mesh.brdf = cap.brdf;
        gi.mesh.cubeSampler = cubeSampler_;
        gi.mesh.linearSampler = cap.linearSampler;
        gi.mesh.clampSampler = cap.clampSampler;
        gi.mesh.nearestSampler = cap.nearestSampler;
        gi.mesh.compareSampler = cap.compareSampler;
        gi.mesh.shadow = shadowTex;
        gi.mesh.joints = joints;
        gi.mesh.morph = morphBuf;
        gi.mesh.inst = instBuf;
        groundDraw = build_ground(graph, arena, *shaders_, gi, list, opaqueCount, groundKey);
    }
    // ===== fim do chão ==========================================================

    // ===== LUZ REBATIDA EM MEIA RESOLUÇÃO (traçado 2) =============================
    // Três passes do rt_gi.frag: os raios de poucas direções por pixel, girados
    // num bloco de 4×4, e o desfoque em dois eixos que respeita a profundidade.
    auto gather_bounce = [&]() -> FGTexture {
        const auto pipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_rt_gi_frag, SurfaceFormat::RGBA16F));
        Mat4 inverseViewProj = Mat4::identity();
        if (!pipe.ok() || !viewDepth.valid() || !rig::inverse(viewProj, inverseViewProj)) {
            mark_incomplete(__FILE__, __LINE__);
            return FGTexture{};
        }
        auto* steps = arena.alloc_array<SceneBlock>(3);
        if (!steps) return FGTexture{};
        FGTexture light{};
        for (u32 k = 0; k < 3; ++k) {
            steps[k] = header;
            steps[k].shadowMatrix = inverseViewProj;
            steps[k].rtLight.w = static_cast<f32>(k);
            TextureDesc td;
            td.width = giWidth;
            td.height = k == 2 ? giHeight * 2u : giHeight;   // o último empilha a profundidade
            td.format = SurfaceFormat::RGBA16F;
            td.sampled = true;
            td.renderTarget = true;
            const char* label = k == 0 ? "3d-rt-luz" : "3d-rt-luz-desfoque";
            const FGTexture out = graph.create_texture(label, td);
            struct LightCap { PipelineHandle p; FGTexture depth, light, probe; TextureHandle white; u64 nearest, linear; const SceneBlock* u; }
                lc{*pipe, viewDepth, light, cap.probe, white_, cap.nearestSampler, cap.clampSampler, &steps[k]};
            const u32 pass = graph.add_raster_pass(label, PassStage::Scene3D, out, LoadOp::DontCare, Vec4{}, [lc](PassContext& pc) {
                CommandList& c = pc.cmds;
                c.bind_pipeline(lc.p);
                c.bind_texture(0, pc.texture(lc.depth), SamplerHandle{lc.nearest});
                c.bind_texture(1, lc.light.valid() ? pc.texture(lc.light) : lc.white, SamplerHandle{lc.nearest});
                c.bind_texture(2, pc.texture(lc.probe), SamplerHandle{lc.linear});
                c.set_uniforms(lc.u, sizeof(SceneBlock));
                c.draw(3);
            });
            if (pass == kInvalidIndex) return FGTexture{};
            graph.read(pass, viewDepth);
            graph.read(pass, cap.probe);
            if (light.valid()) graph.read(pass, light);
            light = out;
        }
        return light;
    };

    // ===== 1.2.0 F2: A SONDA DINÂMICA DO TRAÇADO DE RAIOS =========================
    // 6 faces de cubo da posição da câmera num atlas 3×2, com o PBR de
    // sempre (luzes, sombras, céu do grupo) e também os objetos FORA DA TELA;
    // depois os níveis de desfoque (por direção, sem costura entre faces) e a
    // montagem empilhada que o pbr_rt.frag lê no slot 6 (layout em
    // SceneRenderer.hpp, RayTracingTier). Em qualquer falha os desenhos `rt`
    // voltam ao pbr.frag: o grupo sai pelo renderizador de sempre, sem erro.
    if (rtOn) {
        auto build_probe = [&]() -> FGTexture {
            const u32 F = rt.faceSize, Fs = std::max(4u, rt.faceSize / 4u);
            auto skyKey = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag,
                                                SurfaceFormat::RGBA16F);
            skyKey.sampleCount = 1;
            skyKey.hasColor1 = true;
            const auto skyFlat = shaders_->pipeline(skyKey);
            skyKey.hasDepth = true;
            skyKey.depthFormat = SurfaceFormat::Depth32F;
            const auto skyDepth = shaders_->pipeline(skyKey);
            const auto levelPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_rt_probe_frag,
                                                                              SurfaceFormat::RGBA16F));
            if (!skyFlat.ok() || !skyDepth.ok() || !levelPipe.ok() || !ibl || rtLevels < 2) return FGTexture{};

            // --- O que a sonda vê: opacos PBR (na tela e fora dela) ---------------
            std::vector<const Draw*> sources;
            sources.reserve(opaqueCount + rtOffscreen.size());
            auto lit = [](const Draw& d) { return d.material && d.block && d.block->alpha.z == 0.0f; };
            for (u32 i = 0; i < opaqueCount; ++i) if (lit(list[i])) sources.push_back(&list[i]);
            for (const Draw& d : rtOffscreen) if (lit(d)) sources.push_back(&d);
            const u32 n = static_cast<u32>(sources.size());

            // Faces: mesma convenção de local_face (pbr_body.glsl), Z reverso de far infinito.
            static const Vec3 kF[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            static const Vec3 kR[6] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}, {1, 0, 0}, {-1, 0, 0}};
            static const Vec3 kU[6] = {{0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
            const Mat4 faceProj = reverse_z_perspective(1.57079633f, 1.0f, rtNear);
            struct ProbeSky { Mat4 view; Vec4 projection; Vec4 light; Vec4 post; Vec4 unframeX; Vec4 unframeY; };
            struct ProbeCap {
                Draw* draws = nullptr;
                u32 stride = 0, side = 0, skySide = 0;
                u32 count[6]{};   ///< desenhos de cada face (em draws[f * stride + i])
                PipelineHandle sky{}, skyFlat{};
                ProbeSky skyU[6]{}, skyIrrU[6]{};
                TextureHandle skyTex{}, irradiance{}, white{}, flatNormal{};
                SamplerHandle cubeSampler{};
                u64 linearSampler = 0, clampSampler = 0, nearestSampler = 0, compareSampler = 0;
                FGTexture shadow{}, localShadow{};
                BufferHandle joints{}, morph{}, inst{};
                EnvSlot sceneEnv{};
            };
            auto* pcap = static_cast<ProbeCap*>(arena.alloc(sizeof(ProbeCap), alignof(ProbeCap)));
            Draw* faceDraws = n ? arena.alloc_array<Draw>(static_cast<usize>(n) * 6u) : nullptr;
            if (!pcap || (n && !faceDraws)) return FGTexture{};
            new (pcap) ProbeCap{};
            Mat4 faceVP[6];
            for (u32 f = 0; f < 6; ++f) {
                const Vec3 R = kR[f], U = kU[f], Fw = kF[f];
                Mat4 view;
                view.col[0] = Vec4{R.x, U.x, Fw.x, 0};
                view.col[1] = Vec4{R.y, U.y, Fw.y, 0};
                view.col[2] = Vec4{R.z, U.z, Fw.z, 0};
                view.col[3] = Vec4{-R.dot(rtCenter), -U.dot(rtCenter), -Fw.dot(rtCenter), 1};
                faceVP[f] = faceProj * view;
                // O céu do grupo (o especular nítido, com giro e intensidade) atrás
                // dos objetos; e a irradiância estática para a força do GI.
                // 1.2.4: derivadas zeradas (projection.z = 0) = nível 0 do
                // especular, nítido. Antes o nível saía da pegada do texel da
                // face: os níveis do pré-filtrado são de RUGOSIDADE, então o
                // Médio (faces de 128 px) via o céu já borrado (espelho com
                // reflexo borrado e chão claro) e o Alto não. O desfoque pela
                // rugosidade vem dos níveis da sonda.
                pcap->skyU[f] = ProbeSky{view, Vec4{1.0f, 1.0f, 0.0f, 0.0f},
                                         Vec4{frame.environment.rotation, frame.environment.intensity, 1.0f, 0.0f}, Vec4{},
                                         Vec4{1, 0, 0, 0}, Vec4{0, 1, 0, 0}};
                pcap->skyIrrU[f] = pcap->skyU[f];
                pcap->skyIrrU[f].projection.z = 0.0f;   // LOD 0 da irradiância
            }
            // Blocos por face: a câmera vira o centro da sonda; sem AO de tela
            // (é da câmera) e o recorte por cobertura vira descarte (1 amostra).
            // O bloco é grande (kB): só é copiado para a face em que a peça aparece.
            struct FaceBlocks { SceneBlock* at[6]{}; };
            std::unordered_map<const SceneBlock*, FaceBlocks> faceBlocks;
            std::vector<std::pair<PipelineKey, PipelineHandle>> probePipes;
            for (u32 i = 0; i < n; ++i) {
                const Draw& src = *sources[i];
                FaceBlocks& faces = faceBlocks[src.block];
                // O pipeline do reflexo do chão (1 amostra, MRT) sem o espelho.
                PipelineKey key = ground_reflection_key(groundKey(src));
                key.frontFaceCCW = !key.frontFaceCCW;
                PipelineHandle pipe{};
                for (const auto& kv : probePipes) if (kv.first == key) { pipe = kv.second; break; }
                if (!pipe.valid()) {
                    const auto found = shaders_->pipeline(key);
                    if (!found.ok()) return FGTexture{};
                    pipe = *found;
                    probePipes.emplace_back(key, pipe);
                }
                for (u32 f = 0; f < 6; ++f) {
                    // Cada face só recebe o que enxerga: quase todo objeto cabe em
                    // uma ou duas das seis (sem caixa conhecida, vai em todas).
                    if (src.box.valid() && outside_frustum(faceVP[f], src.box, rtNear)) continue;
                    SceneBlock*& block = faces.at[f];
                    if (!block) {
                        block = arena.alloc_array<SceneBlock>(1);
                        if (!block) return FGTexture{};
                        *block = *src.block;
                        block->viewProj = faceVP[f];
                        block->cameraPos = Vec4{rtCenter, src.block->cameraPos.w};
                        block->aoParams.x = 0.0f;
                        if (block->alpha.y > 2.5f) block->alpha.y = 1.0f;
                        block->rtProbe = Vec4{};
                        block->glass.y = 0.0f;
                    }
                    Draw d = src;
                    d.block = block;
                    d.pipeline = pipe;
                    d.rt = false;
                    faceDraws[f * n + pcap->count[f]++] = d;
                }
            }
            pcap->draws = faceDraws;
            pcap->stride = n;
            pcap->side = F;
            pcap->skySide = Fs;
            pcap->sky = *skyDepth;
            pcap->skyFlat = *skyFlat;
            pcap->skyTex = cap.prefiltered;
            pcap->irradiance = cap.irradiance;
            pcap->white = white_;
            pcap->flatNormal = flatNormal_;
            pcap->cubeSampler = cubeSampler_;
            pcap->linearSampler = cap.linearSampler;
            pcap->clampSampler = cap.clampSampler;
            pcap->nearestSampler = cap.nearestSampler;
            pcap->compareSampler = cap.compareSampler;
            pcap->shadow = shadowTex;
            pcap->localShadow = localAtlas;
            pcap->joints = joints;
            pcap->morph = morphBuf;
            pcap->inst = instBuf;
            pcap->sceneEnv = envSlots[0];

            TextureDesc td;
            td.format = SurfaceFormat::RGBA16F;
            td.sampled = true;
            td.renderTarget = true;
            // --- Irradiância estática do céu (a força 0 do GI) --------------------
            TextureDesc skyD = td;
            skyD.width = 3 * Fs;
            skyD.height = 2 * Fs;
            TextureDesc skyScratchD = skyD;
            skyScratchD.sampled = false;
            const FGTexture skyScratch = graph.create_texture("3d-rt-ceu-exibicao", skyScratchD);
            const FGTexture skyIrr = graph.create_texture("3d-rt-ceu", skyD);
            const ProbeCap* cp = pcap;
            const u32 skyPass = graph.add_raster_pass("3d-rt-ceu", PassStage::Scene3D, skyScratch, LoadOp::Clear, Vec4{},
                                                      [cp](PassContext& pc) {
                CommandList& c = pc.cmds;
                for (u32 f = 0; f < 6; ++f) {
                    c.set_viewport(static_cast<f32>((f % 3) * cp->skySide), static_cast<f32>((f / 3) * cp->skySide),
                                   static_cast<f32>(cp->skySide), static_cast<f32>(cp->skySide));
                    c.bind_pipeline(cp->skyFlat);
                    c.set_uniforms(&cp->skyIrrU[f], sizeof(ProbeSky));
                    c.bind_texture(0, cp->irradiance, cp->cubeSampler);
                    c.bind_texture(1, cp->irradiance, cp->cubeSampler);
                    c.draw(3);
                }
            });
            if (skyPass == kInvalidIndex) return FGTexture{};
            graph.set_color1(skyPass, skyIrr);

            // --- As 6 faces ------------------------------------------------------
            TextureDesc faceD = td;
            faceD.width = 3 * F;
            faceD.height = 2 * F;
            TextureDesc faceScratchD = faceD;
            faceScratchD.sampled = false;
            TextureDesc faceDepthD = faceD;
            faceDepthD.format = SurfaceFormat::Depth32F;
            const FGTexture faceScratch = graph.create_texture("3d-rt-sonda-exibicao", faceScratchD);
            const FGTexture faceHdr = graph.create_texture("3d-rt-sonda", faceD);
            const FGTexture faceDepth = graph.create_texture("3d-rt-sonda-prof", faceDepthD);
            const u32 probePass = graph.add_raster_pass_depth("3d-rt-sonda", PassStage::Scene3D, faceScratch, LoadOp::Clear,
                Vec4{0, 0, 0, 0}, faceDepth, LoadOp::Clear, true, 0.0f, [cp, overriddenMaterials](PassContext& pc) {
                CommandList& c = pc.cmds;
                for (u32 f = 0; f < 6; ++f) {
                    c.set_viewport(static_cast<f32>((f % 3) * cp->side), static_cast<f32>((f / 3) * cp->side),
                                   static_cast<f32>(cp->side), static_cast<f32>(cp->side));
                    c.bind_pipeline(cp->sky);
                    c.set_uniforms(&cp->skyU[f], sizeof(ProbeSky));
                    c.bind_texture(0, cp->skyTex, cp->cubeSampler);
                    c.bind_texture(1, cp->skyTex, cp->cubeSampler);
                    c.draw(3);
                    PipelineHandle bound{};
                    const GpuModel* boundModel = nullptr;
                    const GpuMaterial* boundMat = nullptr;
                    const EnvSlot* boundEnv = nullptr;
                    const SceneBlock* boundBlock = nullptr;
                    BufferHandle boundStorage{};
                    for (u32 i = 0; i < cp->count[f]; ++i) {
                        const Draw& d = cp->draws[f * cp->stride + i];
                        if (!(d.pipeline == bound)) {
                            c.bind_pipeline(d.pipeline);
                            bound = d.pipeline;
                            boundMat = nullptr;
                            boundEnv = nullptr;
                            boundBlock = nullptr;
                            boundStorage = {};
                            boundModel = nullptr;
                            c.bind_texture(8, pc.texture(cp->shadow), SamplerHandle{cp->compareSampler});
                            c.bind_texture(9, pc.texture(cp->localShadow), SamplerHandle{cp->compareSampler});
                            c.bind_texture(10, cp->white, SamplerHandle{cp->clampSampler});
                            c.bind_texture(11, pc.texture(cp->shadow), SamplerHandle{cp->nearestSampler});
                        }
                        if (d.material != boundMat) {
                            const TextureHandle fallback[5] = {cp->white, cp->white, cp->flatNormal, cp->white, cp->white};
                            for (u32 k = 0; k < 5; ++k) {
                                const bool has = d.material->tex[k].valid();
                                c.bind_texture(k, has ? d.material->tex[k] : fallback[k],
                                               has && d.material->samp[k].valid() ? d.material->samp[k] : SamplerHandle{cp->linearSampler});
                            }
                            if (d.material->graphBase.valid())
                                c.bind_texture(0, pc.texture(d.material->graphBase),
                                               d.material->samp[0].valid() ? d.material->samp[0] : SamplerHandle{cp->linearSampler});
                            boundMat = d.material;
                        }
                        const EnvSlot* e = d.env ? d.env : &cp->sceneEnv;
                        if (e != boundEnv) {
                            c.bind_texture(5, e->irradiance, cp->cubeSampler);
                            c.bind_texture(6, e->prefiltered, cp->cubeSampler);
                            c.bind_texture(7, e->brdf, SamplerHandle{cp->clampSampler});
                            boundEnv = e;
                        }
                        const BufferHandle storage = d.skinned ? cp->joints : d.instanceCount > 1 ? cp->inst : BufferHandle{};
                        if (storage.valid() && storage != boundStorage) {
                            c.bind_storage_buffer(storage);
                            boundStorage = storage;
                        }
                        if (d.block != boundBlock) {
                            c.set_uniforms(d.block, sizeof(SceneBlock));
                            boundBlock = d.block;
                        }
                        if (d.morph) {
                            c.bind_vertex_buffer(0, cp->morph, d.morphPos);
                            c.bind_vertex_buffer(1, cp->morph, d.morphShade);
                            if (d.model->skin.valid())
                                c.bind_vertex_buffer(2, d.model->skin, static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex));
                            c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                            boundModel = nullptr;
                            c.push_constants(&d.push, sizeof(MeshPush));
                            c.draw_indexed(d.indexCount, std::max(1u, d.instanceCount), d.firstIndex, 0, 0);
                            continue;
                        }
                        if (d.model != boundModel || d.skinned) {
                            c.bind_vertex_buffer(0, d.model->positions, 0);
                            c.bind_vertex_buffer(1, d.model->shading, 0);
                            if (d.model->skin.valid()) c.bind_vertex_buffer(2, d.model->skin, 0);
                            c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                            boundModel = d.model;
                        }
                        c.push_constants(&d.push, sizeof(MeshPush));
                        c.draw_indexed(d.indexCount, std::max(1u, d.instanceCount), d.firstIndex, d.prim->vertexOffset, 0);
                    }
                }
            });
            if (probePass == kInvalidIndex) return FGTexture{};
            graph.set_color1(probePass, faceHdr);
            if (shadowTex.valid()) graph.read(probePass, shadowTex);
            if (localAtlas.valid() && localAtlas != shadowTex) graph.read(probePass, localAtlas);
            {
                std::vector<FGTexture> layerReads;
                for (u32 i = 0; i < n; ++i) {
                    const FGTexture t = sources[i]->material->graphBase;
                    if (t.valid() && std::find(layerReads.begin(), layerReads.end(), t) == layerReads.end()) {
                        layerReads.push_back(t);
                        graph.read(probePass, t);
                    }
                }
            }

            // --- Níveis: 0 = radiância + distância; k = desfoque por direção ------
            struct LevelParams { Vec4 cfg; };
            const u64 nearest = cap.nearestSampler, linear = cap.clampSampler;
            FGTexture levels[8]{};
            for (u32 k = 0; k < rtLevels && k < 8; ++k) {
                const u32 side = F >> k;
                TextureDesc ld = td;
                ld.width = 3 * side;
                ld.height = 2 * side;
                levels[k] = graph.create_texture("3d-rt-nivel", ld);
                const FGTexture src = k == 0 ? faceHdr : levels[k - 1];
                const FGTexture depthSrc = k == 0 ? faceDepth : levels[k - 1];
                struct LCap { PipelineHandle p; FGTexture src, depth; u64 sampler; LevelParams u; } lcap{
                    *levelPipe, src, depthSrc, k == 0 ? nearest : linear,
                    LevelParams{Vec4{k == 0 ? 0.0f : 1.0f, static_cast<f32>(side), rtNear, static_cast<f32>(k == 0 ? side : side * 2)}}};
                const u32 lp = graph.add_raster_pass("3d-rt-nivel", PassStage::Scene3D, levels[k], LoadOp::DontCare, Vec4{},
                                                     [lcap](PassContext& pc) {
                    pc.cmds.bind_pipeline(lcap.p);
                    pc.cmds.bind_texture(0, pc.texture(lcap.src), SamplerHandle{lcap.sampler});
                    pc.cmds.bind_texture(1, pc.texture(lcap.depth), SamplerHandle{lcap.sampler});
                    pc.cmds.set_uniforms(&lcap.u, sizeof(lcap.u));
                    pc.cmds.draw(3);
                });
                if (lp == kInvalidIndex) return FGTexture{};
                graph.read(lp, src);
                if (depthSrc != src) graph.read(lp, depthSrc);
            }

            // --- Montagem: níveis empilhados + a irradiância do céu ---------------
            TextureDesc packD = td;
            packD.width = 3 * F;
            packD.height = 4 * F;
            const FGTexture pack = graph.create_texture("3d-rt-sonda-niveis", packD);
            struct PCap { PipelineHandle p; FGTexture levels[8]; FGTexture sky; u32 count, side, skySide; u64 sampler; } pk{};
            pk.p = *levelPipe;
            for (u32 k = 0; k < 8; ++k) pk.levels[k] = levels[k];
            pk.sky = skyIrr;
            pk.count = std::min(rtLevels, 8u);
            pk.side = F;
            pk.skySide = Fs;
            pk.sampler = nearest;
            const u32 packPass = graph.add_raster_pass("3d-rt-sonda-niveis", PassStage::Scene3D, pack, LoadOp::Clear, Vec4{},
                                                       [pk](PassContext& pc) {
                CommandList& c = pc.cmds;
                const LevelParams copy{Vec4{2.0f, 0.0f, 0.0f, 0.0f}};
                c.bind_pipeline(pk.p);
                c.set_uniforms(&copy, sizeof(copy));
                for (u32 k = 0; k <= pk.count; ++k) {
                    const bool sky = k == pk.count;
                    const u32 side = sky ? pk.skySide : pk.side >> k;
                    // Nível k em (0, 4F − 4·lado); o céu em (1,5F; 2F) — ver pbr_body.glsl.
                    const f32 x = sky ? 1.5f * static_cast<f32>(pk.side) : 0.0f;
                    const f32 y = sky ? 2.0f * static_cast<f32>(pk.side) : static_cast<f32>(4 * pk.side - 4 * side);
                    c.set_viewport(x, y, static_cast<f32>(3 * side), static_cast<f32>(2 * side));
                    const FGTexture src = sky ? pk.sky : pk.levels[k];
                    c.bind_texture(0, pc.texture(src), SamplerHandle{pk.sampler});
                    c.bind_texture(1, pc.texture(src), SamplerHandle{pk.sampler});
                    c.draw(3);
                }
            });
            if (packPass == kInvalidIndex) return FGTexture{};
            for (u32 k = 0; k < pk.count; ++k) graph.read(packPass, levels[k]);
            graph.read(packPass, skyIrr);
            stats_.rayTracingProbe = std::max(stats_.rayTracingProbe, F);
            for (const u32 k : pcap->count) stats_.rayTracingDraws += k;
            return pack;
        };
        cap.probe = build_probe();
        if (cap.probe.valid() && gatherOn && !depthPrepass.empty()) {
            cap.bounce = gather_bounce();
            if (!cap.bounce.valid()) cap.probe = FGTexture{};
        } else if (cap.probe.valid() && gatherOn) {
            // Só vidro ou transparente em cena: não há profundidade opaca onde juntar a luz
            // rebatida; estes desenhos ficam com a luz difusa do céu.
            for (u32 i = 0; i < total && cap.probe.valid(); ++i) {
                if (!list[i].rt || !list[i].advanced || !list[i].block) continue;
                auto* alone = arena.alloc_array<SceneBlock>(1);
                if (!alone) { cap.probe = FGTexture{}; break; }
                *alone = *list[i].block;
                alone->rtLight.x = 0.0f;
                list[i].block = alone;
            }
        }
        if (!cap.probe.valid()) {
            // Sem sonda: o renderizador de sempre (pbr.frag), sem erro.
            for (u32 i = 0; i < total; ++i) {
                if (!list[i].rt) continue;
                list[i].pipeline = list[i].basePipeline;
                list[i].rt = false;
                list[i].advanced = material_shader(*list[i].material) != MaterialShader::Basic;
            }
            ++stats_.rayTracingFallbacks;
        }
    }
    PipelineHandle skyPipe{};
    const bool skyReady = frame.environment.showBackground && background_.valid() && envKey_ == key_of(frame.environment);
    if (frame.environment.showBackground && !skyReady) mark_incomplete(__FILE__, __LINE__);
    if (skyReady) {
        auto key = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag, SurfaceFormat::RGBA16F);
        key.hasDepth = true; key.depthFormat = SurfaceFormat::Depth32F;
        key.sampleCount = static_cast<u8>(passSamples_);
        key.hasColor1 = passMrt_;
        auto pipe = shaders_->pipeline(key); if (pipe.ok()) skyPipe = *pipe;
        else mark_incomplete(__FILE__, __LINE__);
    }
    struct SkyBlock { Mat4 view; Vec4 projection; Vec4 light; Vec4 post; Vec4 unframeX; Vec4 unframeY; };
    // Fundo: LOD pela pegada do pixel (textureGrad no shader) × o desfoque;
    // desfoque forte mistura o especular pré-filtrado (liso, GGX).
    const BackgroundSampling bgs = background_sampling(frame.environment.backgroundBlur, frame.camera.fovY, height,
                                                       backgroundSize_, prefilteredMips_);
    Mat4 unframe = Mat4::identity();
    Mat4 inverseImage;
    if (skyReady && rig::inverse(frame.camera.imageTransform, inverseImage)) unframe = inverseImage;
    const SkyBlock sky{frame.camera.view, Vec4{aspect, std::tan(frame.camera.fovY*.5f), bgs.gradScale, bgs.specLod},
        // Exposição do grupo = 1 aqui: ela é aplicada no pós, junto dos modelos.
        Vec4{frame.environment.rotation, frame.environment.intensity, 1.0f, bgs.specBlend}, Vec4{},
        Vec4{unframe.col[0].x, unframe.col[1].x, unframe.col[3].x, 0},
        Vec4{unframe.col[0].y, unframe.col[1].y, unframe.col[3].y, 0}};
    const TextureHandle skyTexture = background_;
    // Grupo SÓ de fundo (o panorama no fundo da pilha, sem modelo, plano,
    // partícula nem chão): um passe de tela cheia de 1 amostra, sem
    // profundidade e sem pós — o tone map vai no próprio shader do céu. Custa
    // um passe, não um passe 3D com MSAA + a cadeia do pós.
    if (frame.instances.empty() && planeCount == 0 && !partList && !groundDraw.valid() && frame.environment.showBackground) {
        PipelineHandle direct{};
        if (skyReady) {
            auto key = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag,
                                             SurfaceFormat::RGBA16F);
            if (auto pipe = shaders_->pipeline(key); pipe.ok()) direct = *pipe;
            else mark_incomplete(__FILE__, __LINE__);
        }
        SkyBlock skyDirect = sky;
        skyDirect.post = Vec4{std::clamp(frame.environment.exposure, 0.01f, 64.0f),
                              static_cast<f32>(std::min(frame.post.toneMapper, 5u)), 1.0f, 0.0f};
        struct SkyCap { PipelineHandle p; TextureHandle panorama, blurred; SamplerHandle sampler; SkyBlock u; }
            skyCap{direct, skyTexture, cap.prefiltered, cubeSampler_, skyDirect};
        graph.add_raster_pass("3d-fundo", PassStage::Scene3D, color, LoadOp::Clear, Vec4{0, 0, 0, 0},
                              [skyCap](PassContext& pc) {
            if (!skyCap.p.valid()) return;   // ambiente ainda gerando: transparente até ficar pronto
            pc.cmds.bind_pipeline(skyCap.p);
            pc.cmds.set_uniforms(&skyCap.u, sizeof(skyCap.u));
            pc.cmds.bind_texture(0, skyCap.panorama, skyCap.sampler);
            pc.cmds.bind_texture(1, skyCap.blurred, skyCap.sampler);
            pc.cmds.draw(3);
        });
        outColor = color;
        return true;
    }
    // ===== O FUNDO DO VIDRO =======================================================
    // Os opacos (e o céu do grupo) numa amostra, e a cadeia de níveis borrados que
    // o vidro áspero lê. Só com vidro na tela; na falha ele volta à transparência.
    if (glassOn && std::any_of(list + opaqueCount, list + total, [](const Draw& d) { return d.advanced && d.block->glass.y > 0.5f; })) {
        const auto behind_glass = [&]() -> FGTexture {
            const auto blurPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_glass_backdrop_frag, SurfaceFormat::RGBA16F));
            if (!blurPipe.ok()) return FGTexture{};
            PipelineHandle backSky{};
            if (skyReady) {
                auto key = PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_environment_frag, SurfaceFormat::RGBA16F);
                key.hasDepth = true;
                key.depthFormat = SurfaceFormat::Depth32F;
                key.hasColor1 = true;
                const auto pipe = shaders_->pipeline(key);
                if (!pipe.ok()) return FGTexture{};
                backSky = *pipe;
            }
            Draw* solids = arena.alloc_array<Draw>(std::max(opaqueCount, 1u));
            if (!solids) return FGTexture{};
            u32 solidCount = 0;
            std::unordered_map<const SceneBlock*, const SceneBlock*> plain;
            for (u32 i = 0; i < opaqueCount; ++i) {
                Draw d = list[i];
                if (!d.block || !d.material || d.material->factors.holdout) continue;
                const SceneBlock*& own = plain[d.block];
                if (!own) {
                    auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
                    if (!b) return FGTexture{};
                    *b = *d.block;
                    if (b->alpha.y > 2.5f) b->alpha.y = 1.0f;   // MASK por cobertura → descarte (1 amostra)
                    b->aoParams.x = 0.0f;
                    b->localAtlas.w = 0.0f;
                    own = b;
                }
                // ground_reflection_key inverte as faces para o espelho; aqui não há espelho.
                PipelineKey key = ground_reflection_key(groundKey(d));
                key.frontFaceCCW = !key.frontFaceCCW;
                const auto pipe = shaders_->pipeline(key);
                if (!pipe.ok()) return FGTexture{};
                d.block = own;
                d.pipeline = *pipe;
                solids[solidCount++] = d;
            }
            TextureDesc td;
            td.width = glassWidth;
            td.height = glassHeight;
            td.format = SurfaceFormat::RGBA16F;
            td.sampled = true;
            td.renderTarget = true;
            TextureDesc unseen = td;
            unseen.sampled = planeCount > 0;
            TextureDesc zd = unseen;
            zd.format = SurfaceFormat::Depth32F;
            zd.transient = true;
            const FGTexture shown = graph.create_texture("3d-vidro-fundo-exibicao", unseen);
            const FGTexture backDepth = graph.create_texture("3d-vidro-fundo-prof", zd);
            FGTexture level = graph.create_texture("3d-vidro-fundo", td);
            GroundMeshContext x;
            x.white = white_;
            x.flatNormal = flatNormal_;
            x.irradiance = cap.irradiance;
            x.prefiltered = cap.prefiltered;
            x.brdf = cap.brdf;
            x.cubeSampler = cubeSampler_;
            x.linearSampler = cap.linearSampler;
            x.clampSampler = cap.clampSampler;
            x.nearestSampler = cap.nearestSampler;
            x.compareSampler = cap.compareSampler;
            x.shadow = shadowTex;
            x.joints = joints;
            x.morph = morphBuf;
            x.inst = instBuf;
            // Camadas 2D do espaço 3D (um vídeo atrás do vidro): as simples; as
            // recortadas, em volume ou estilhaçadas ficam de fora, como no chão.
            PipelineHandle planeSolid{}, planeEdge{};
            u32 flatCount = 0;
            const ScenePlane** flat = nullptr;
            if (planeCount > 0) {
                const auto solid = shaders_->pipeline(ground_reflection_key(plane_key(false, false, false, false)));
                const auto edge = shaders_->pipeline(ground_reflection_key(plane_key(true, false, false, false)));
                flat = arena.alloc_array<const ScenePlane*>(planeCount);
                if (!solid.ok() || !edge.ok() || !flat) return FGTexture{};
                planeSolid = *solid;
                planeEdge = *edge;
                for (u32 k = 0; k < planeCount; ++k)
                    if (const ScenePlane& p = planeList[k]; !p.periodic.count && !p.extrusion.count && !p.shatter.pieces) flat[flatCount++] = &p;
            }
            struct BackCap { Draw* draws; u32 count; GroundMeshContext x; PipelineHandle sky; TextureHandle panorama, blurred; SamplerHandle cube; const SkyBlock* u;
                             const ScenePlane** planes; u32 planeCount; PipelineHandle planeSolid, planeEdge; };
            auto* skyU = static_cast<SkyBlock*>(arena.alloc(sizeof(SkyBlock), 16));
            if (!skyU) return FGTexture{};
            *skyU = sky;
            const BackCap bc{solids, solidCount, x, backSky, skyTexture, cap.prefiltered, cubeSampler_, skyU, flat, flatCount, planeSolid, planeEdge};
            const u32 pass = graph.add_raster_pass_depth("3d-vidro-fundo", PassStage::Scene3D, shown, LoadOp::Clear, Vec4{},
                                                         backDepth, LoadOp::Clear, false, 0.0f, [bc](PassContext& pc) {
                if (bc.sky.valid()) {
                    pc.cmds.bind_pipeline(bc.sky);
                    pc.cmds.set_uniforms(bc.u, sizeof(SkyBlock));
                    pc.cmds.bind_texture(0, bc.panorama, bc.cube);
                    pc.cmds.bind_texture(1, bc.blurred, bc.cube);
                    pc.cmds.draw(3);
                }
                ground_record_draws(pc.cmds, pc, bc.draws, bc.count, bc.x, nullptr);
                for (u32 phase = 0; phase < 2 && bc.planeCount; ++phase) {
                    pc.cmds.bind_pipeline(phase ? bc.planeEdge : bc.planeSolid);
                    for (u32 k = 0; k < bc.planeCount; ++k) {
                        const ScenePlane& p = *bc.planes[k];
                        pc.cmds.bind_texture(0, pc.texture(p.texture), SamplerHandle{p.sampler});
                        pc.cmds.set_uniforms(&p.light, sizeof(p.light));
                        struct { Mat4 m; Vec4 region; Vec4 uv; Vec4 params; } push{p.clipFromLayer, p.region, Vec4{0, 0, 1, 1},
                            Vec4{p.opacity, static_cast<f32>(phase), 0, 0}};
                        pc.cmds.push_constants(&push, sizeof(push));
                        pc.cmds.draw(6u);
                    }
                }
            });
            if (pass == kInvalidIndex) return FGTexture{};
            graph.set_color1(pass, level);
            if (shadowTex.valid()) graph.read(pass, shadowTex);
            ground_read_layers(graph, pass, solids, solidCount);
            for (u32 k = 0; k < flatCount; ++k) graph.read(pass, flat[k]->texture);

            struct BlurCap { PipelineHandle p; FGTexture src[kGlassLevels]; u64 sampler; Vec4 cfg; u32 w, h; } blur{};
            blur.p = *blurPipe;
            blur.sampler = cap.clampSampler;
            blur.w = glassWidth;
            blur.h = glassHeight;
            if (flatCount > 0) {   // a camada 2D está na cor de exibição: soma na cena linear
                struct SumCap { PipelineHandle p; FGTexture scene, shown; u64 sampler; Vec4 cfg; } sum{*blurPipe, level, shown, cap.clampSampler, Vec4{2.0f, 0, 0, 0}};
                const FGTexture both = graph.create_texture("3d-vidro-fundo-soma", td);
                const u32 add = graph.add_raster_pass("3d-vidro-fundo-soma", PassStage::Scene3D, both, LoadOp::DontCare, Vec4{}, [sum](PassContext& pc) {
                    pc.cmds.bind_pipeline(sum.p);
                    pc.cmds.bind_texture(0, pc.texture(sum.scene), SamplerHandle{sum.sampler});
                    pc.cmds.bind_texture(1, pc.texture(sum.shown), SamplerHandle{sum.sampler});
                    pc.cmds.set_uniforms(&sum.cfg, sizeof(sum.cfg));
                    pc.cmds.draw(3);
                });
                if (add == kInvalidIndex) return FGTexture{};
                graph.read(add, level);
                graph.read(add, shown);
                level = both;
            }
            blur.src[0] = level;
            for (u32 k = 1; k < kGlassLevels; ++k) {
                BlurCap one = blur;
                one.src[0] = level;
                one.cfg = Vec4{1.0f, 1.0f / static_cast<f32>(td.width), 1.0f / static_cast<f32>(td.height), 0.0f};
                td.width = std::max(1u, td.width / 2u);
                td.height = std::max(1u, td.height / 2u);
                const FGTexture next = graph.create_texture("3d-vidro-nivel", td);
                const u32 down = graph.add_raster_pass("3d-vidro-nivel", PassStage::Scene3D, next, LoadOp::DontCare, Vec4{}, [one](PassContext& pc) {
                    pc.cmds.bind_pipeline(one.p);
                    pc.cmds.bind_texture(0, pc.texture(one.src[0]), SamplerHandle{one.sampler});
                    pc.cmds.bind_texture(1, pc.texture(one.src[0]), SamplerHandle{one.sampler});
                    pc.cmds.set_uniforms(&one.cfg, sizeof(one.cfg));
                    pc.cmds.draw(3);
                });
                if (down == kInvalidIndex) return FGTexture{};
                graph.read(down, level);
                blur.src[k] = level = next;
            }
            // Níveis empilhados numa textura só (o backend não grava mips no grafo).
            td.width = glassWidth;
            td.height = glassHeight * 2u;
            const FGTexture stack = graph.create_texture("3d-vidro-niveis", td);
            const u32 join = graph.add_raster_pass("3d-vidro-niveis", PassStage::Scene3D, stack, LoadOp::Clear, Vec4{}, [blur](PassContext& pc) {
                pc.cmds.bind_pipeline(blur.p);
                pc.cmds.set_uniforms(&blur.cfg, sizeof(blur.cfg));
                for (u32 k = 0; k < kGlassLevels; ++k) {
                    const f32 s = 1.0f / static_cast<f32>(1u << k);
                    pc.cmds.set_viewport(0.0f, (1.0f - s) * 2.0f * static_cast<f32>(blur.h), static_cast<f32>(blur.w) * s, static_cast<f32>(blur.h) * s);
                    pc.cmds.bind_texture(0, pc.texture(blur.src[k]), SamplerHandle{blur.sampler});
                    pc.cmds.bind_texture(1, pc.texture(blur.src[k]), SamplerHandle{blur.sampler});
                    pc.cmds.draw(3);
                }
            });
            if (join == kInvalidIndex) return FGTexture{};
            for (u32 k = 0; k < kGlassLevels; ++k) graph.read(join, blur.src[k]);
            return stack;
        };
        cap.behindGlass = behind_glass();
        if (!cap.behindGlass.valid()) mark_incomplete(__FILE__, __LINE__);
    }
    // Sem o fundo (falhou, ou o traçado voltou ao de sempre) nenhum bloco pode lê-lo.
    if (!cap.behindGlass.valid()) for (u32 i = 0; i < total; ++i)
        if (list[i].advanced && list[i].block->glass.y > 0.0f) {
            auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
            if (!b) return false;
            *b = *list[i].block;
            b->glass.y = 0.0f;
            list[i].block = b;
        }
    // Z reverso: limpa a profundidade com 0 (o infinito).
    // Com MSAA desenha nos multiamostrados (transitórios) e resolve no fim;
    // sem, direto nos de 1 amostra.
    // 0.4.6: o bloco do passe vai para a arena do quadro (a captura do
    // InplaceFunction tem 512 bytes; com a AO o Cap passou disso).
    void* capMem = arena.alloc(sizeof(Cap), alignof(Cap));
    if (!capMem) return false;
    const Cap* capPtr = new (capMem) Cap(cap);
    // 1.1.4 (1000 modelos 3D, Moto g52): um passe PBR só, com milhões de
    // triângulos, passava do vigia de ~2 s do driver numa amostra do export. Com
    // `passTriangleSplit_` (export, sem MSAA) os desenhos se dividem em partes de
    // até tantos triângulos; cada parte é um passe que continua a cor, o MRT e a
    // profundidade da anterior, e o Renderer pode enviar cada uma separada.
    struct PbrChunk { u32 begin, end; bool first, last; };
    std::vector<PbrChunk> chunks;
    {
        const u64 budget = msaa ? 0u : passTriangleSplit_;
        u32 start = 0;
        u64 tris = 0;
        for (u32 i = 0; i < cap.count; ++i) {
            const u64 t = static_cast<u64>(list[i].indexCount / 3) * std::max(1u, list[i].instanceCount);
            if (budget && i > start && tris + t > budget) {
                chunks.push_back({start, i, chunks.empty(), false});
                start = i;
                tris = 0;
            }
            tris += t;
        }
        chunks.push_back({start, cap.count, chunks.empty(), true});
    }
    std::vector<u32> pbrPasses;
    pbrPasses.reserve(chunks.size());
    auto recordPbr = [&](PbrChunk chunk) {
        return [capPtr, overriddenMaterials, skyPipe, skyTexture, sky, groundDraw, chunk](PassContext& pc) {
        const Cap& cap = *capPtr;
        CommandList& c = pc.cmds;
        PipelineHandle bound{};
        const GpuModel* boundModel = nullptr;
        const GpuMaterial* boundMat = nullptr;
        const void* boundEnv = nullptr;
        const SceneBlock* boundBlock = nullptr;
        BufferHandle boundStorage{};
        if (chunk.first && skyPipe.valid()) {
            c.bind_pipeline(skyPipe); c.set_uniforms(&sky, sizeof(sky));
            c.bind_texture(0, skyTexture, cap.cubeSampler);
            c.bind_texture(1, cap.prefiltered, cap.cubeSampler);   // desfoque forte do fundo
            c.draw(3);
        }
        auto drawPlanes = [&]() {
            if (!cap.planeCount) return;
            // Establish solid depth for every plane before blending any edges/fades.
            // A tilted translucent pixel must blend over the already drawn background,
            // even when the plane centers sort in the opposite depth order.
            for (u32 phase = 0; phase < 2; ++phase) {
                for (u32 k = 0; k < cap.planeCount; ++k) {
                    const ScenePlane& p = cap.planes[k];
                    const bool tile = p.periodic.count != 0;
                    const bool volume=p.extrusion.count!=0;
                    const bool relief=!volume&&p.relief.cells!=0;
                    const bool shattered=!volume&&!relief&&p.shatter.pieces!=0;
                    c.bind_pipeline(relief ? (phase?cap.reliefBlendPipe:cap.reliefPipe)
                                  : shattered ? (phase?cap.shatterBlendPipe:cap.shatterPipe)
                                  : volume ? (phase?cap.volumeBlendPipe:cap.volumePipe) : tile ? (phase ? cap.tilePlaneBlendPipe : cap.tilePlanePipe)
                                         : (phase ? cap.planeBlendPipe : cap.planePipe));
                    if(relief) {
                        // A malha do relevo: a camada (cor) e o mapa da IA (vértices).
                        c.bind_texture(0, pc.texture(p.texture), SamplerHandle{p.sampler});
                        c.bind_texture(1, p.relief.depth, SamplerHandle{cap.clampSampler});
                        struct ReliefBlock { PlaneLightBlock light; depth_relief::Uniforms mesh; } uniforms{p.light, p.relief.uniforms};
                        static_assert(sizeof(ReliefBlock)==sizeof(PlaneLightBlock)+sizeof(depth_relief::Uniforms));
                        static_assert(sizeof(ReliefBlock)<=binding::kMaxUniformBytes);
                        c.set_uniforms(&uniforms,sizeof(uniforms));
                    } else if(shattered) {
                        // As peças no mundo: luzes do plano + o bloco do efeito.
                        c.bind_texture(0, pc.texture(p.texture), SamplerHandle{p.sampler});
                        struct ShatterBlock { PlaneLightBlock light; shatter3d::Uniforms pieces; } uniforms{p.light, p.shatter.uniforms};
                        static_assert(sizeof(ShatterBlock)==sizeof(PlaneLightBlock)+sizeof(shatter3d::Uniforms));
                        static_assert(sizeof(ShatterBlock)<=binding::kMaxUniformBytes);
                        c.set_uniforms(&uniforms,sizeof(uniforms));
                    } else if(volume) {
                        for(u32 n=0;n<raster_extrude::kTextureSlots;++n)c.bind_texture(n,pc.texture(p.extrusion.textures[n]),SamplerHandle{p.sampler});
                        // O ambiente do grupo, como nos modelos 3D (reflexo na face e nas laterais).
                        const EnvSlot& env=cap.sceneEnv;
                        c.bind_texture(raster_extrude::kIrradianceSlot,env.irradiance,cap.cubeSampler);
                        c.bind_texture(raster_extrude::kPrefilterSlot,env.prefiltered,cap.cubeSampler);
                        c.bind_texture(raster_extrude::kBrdfSlot,env.brdf,SamplerHandle{cap.clampSampler});
                        struct VolumeBlock { PlaneLightBlock light; Mat4 inverseClip,inverseWorld;Vec4 box,params,side,sizes,envParams,sky,ground,material; }
                            uniforms{p.light,p.extrusion.layerFromClip,p.extrusion.layerFromWorld,p.extrusion.box,p.extrusion.params,p.extrusion.sideColor,p.extrusion.sizes,
                                env.block->envParams,env.block->skyColor,env.block->groundColor,p.extrusion.material};
                        static_assert(sizeof(VolumeBlock)==sizeof(PlaneLightBlock)+2*sizeof(Mat4)+8*sizeof(Vec4));
                        static_assert(sizeof(VolumeBlock)<=binding::kMaxUniformBytes);
                        c.set_uniforms(&uniforms,sizeof(uniforms));
                    } else if (tile) {
                        for (u32 n = 0; n < motion_tile::kSceneTileSlots; ++n)
                            c.bind_texture(n, pc.texture(p.periodic.textures[n]), SamplerHandle{p.sampler});
                        struct TileBlock { PlaneLightBlock light; Vec4 ix, iy, iw, box, tile, flags, mips, window; }
                            uniforms{p.light, p.periodic.inverseX, p.periodic.inverseY, p.periodic.inverseW,
                                p.periodic.box, p.periodic.tile, p.periodic.flags, p.periodic.mips, p.periodic.window};
                        static_assert(sizeof(TileBlock) == sizeof(PlaneLightBlock) + 8 * sizeof(Vec4));
                        c.set_uniforms(&uniforms, sizeof(uniforms));
                    } else {
                        c.bind_texture(0, pc.texture(p.texture), SamplerHandle{p.sampler});
                        c.set_uniforms(&p.light, sizeof(p.light));
                    }
                    struct { Mat4 m; Vec4 region; Vec4 uv; Vec4 params; } push{p.clipFromLayer, p.region, Vec4{0, 0, 1, 1}, Vec4{p.opacity, static_cast<f32>(phase), 0, 0}};
                    if (relief && p.relief.fill) {
                        // Relevo 3D: primeiro o fundo estendido atrás das bordas rasgadas.
                        push.params.z = 1.0f;
                        c.push_constants(&push, sizeof(push));
                        c.draw(p.relief.vertex_count());
                        push.params.z = 0.0f;
                    }
                    c.push_constants(&push, sizeof(push));
                    c.draw(relief ? p.relief.vertex_count() : shattered ? p.shatter.vertex_count() : 6u);
                }
            }
        };
        for (u32 i = chunk.begin; i < chunk.end; ++i) {
            if (i == cap.opaqueCount) {
                if (groundDraw.valid()) draw_ground(c, pc, groundDraw);
                drawPlanes();
                if (groundDraw.valid() || cap.planeCount) {
                    // Ground and planes may replace any of these bindings.
                    bound = {};
                    boundModel = nullptr;
                }
            }
            const Draw& d = cap.draws[i];
            if (!(d.pipeline == bound)) {
                c.bind_pipeline(d.pipeline);
                bound = d.pipeline;
                boundMat = nullptr;
                boundEnv = nullptr;
                boundBlock = nullptr;
                boundStorage = {};
                // These texture slots belong to the pass, independently
                // of the textures and HDRI chosen by each material.
                c.bind_texture(8, pc.texture(cap.shadow), SamplerHandle{cap.compareSampler});
                c.bind_texture(9, pc.texture(cap.localShadow), SamplerHandle{cap.compareSampler});
                c.bind_texture(10, cap.ao.valid() ? pc.texture(cap.ao) : cap.white, SamplerHandle{cap.clampSampler});
                c.bind_texture(11, pc.texture(cap.shadow), SamplerHandle{cap.nearestSampler});
            }
            if (d.material != boundMat) {
                const TextureHandle fallback[5] = {cap.white, cap.white, cap.flatNormal, cap.white, cap.white};
                for (u32 k = 0; k < 5; ++k) {
                    const bool has = d.material->tex[k].valid();
                    c.bind_texture(k, has ? d.material->tex[k] : fallback[k],
                                   has && d.material->samp[k].valid() ? d.material->samp[k] : SamplerHandle{cap.linearSampler});
                }
                // 0.3.6: cor de base vinda de uma camada desenhada neste quadro.
                if (d.material->graphBase.valid())
                    c.bind_texture(0, pc.texture(d.material->graphBase),
                                   d.material->samp[0].valid() ? d.material->samp[0] : SamplerHandle{cap.linearSampler});
                boundMat = d.material;
            }
            const EnvSlot* e = d.env ? d.env : &cap.sceneEnv;
            // 1.2.0 F2: no pbr_rt.frag os slots 5/6 são a profundidade crua do
            // atlas das luzes locais e a sonda (chave própria no cache de ligação).
            // O vidro com traçado lê o fundo da tela no slot da luz rebatida.
            const bool rtGlass = d.rt && d.advanced && d.block->glass.y > 0.5f && cap.behindGlass.valid();
            const void* envKey = rtGlass ? static_cast<const void*>(&cap.behindGlass)
                               : d.rt ? static_cast<const void*>(&cap.probe) : static_cast<const void*>(e);
            if (envKey != boundEnv) {
                if (d.rt) {
                    c.bind_texture(5, pc.texture(cap.localShadow), SamplerHandle{cap.nearestSampler});
                    c.bind_texture(6, pc.texture(cap.probe), SamplerHandle{cap.clampSampler});
                } else {
                    c.bind_texture(5, e->irradiance, cap.cubeSampler);
                    c.bind_texture(6, e->prefiltered, cap.cubeSampler);
                }
                if (!d.advanced) c.bind_texture(7, e->brdf, SamplerHandle{cap.clampSampler});
                else if (d.rt && !rtGlass) c.bind_texture(7, cap.bounce.valid() ? pc.texture(cap.bounce) : cap.white, SamplerHandle{cap.nearestSampler});
                else c.bind_texture(7, cap.behindGlass.valid() ? pc.texture(cap.behindGlass) : cap.white, SamplerHandle{cap.clampSampler});
                boundEnv = envKey;
            }
            const BufferHandle storage = d.skinned ? cap.joints : d.instanceCount > 1 ? cap.inst : BufferHandle{};
            if (storage.valid() && storage != boundStorage) {
                c.bind_storage_buffer(storage);
                boundStorage = storage;
            }
            if (d.block != boundBlock) {
                c.set_uniforms(d.block, sizeof(SceneBlock));
                boundBlock = d.block;
            }
            if (d.morph) {
                // Vértices deformados deste quadro: só os desta primitiva, a
                // partir do 0 (a skin continua vindo da malha, deslocada).
                c.bind_vertex_buffer(0, cap.morph, d.morphPos);
                c.bind_vertex_buffer(1, cap.morph, d.morphShade);
                if (d.model->skin.valid()) {
                    c.bind_vertex_buffer(2, d.model->skin, static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex));
                }
                c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                boundModel = nullptr;   // o próximo desenho normal re-liga a malha
                c.push_constants(&d.push, sizeof(MeshPush));
                c.draw_indexed(d.indexCount, std::max(1u, d.instanceCount), d.firstIndex, 0, 0);
                continue;
            }
            if (d.model != boundModel || d.skinned) {
                c.bind_vertex_buffer(0, d.model->positions, 0);
                c.bind_vertex_buffer(1, d.model->shading, 0);
                if (d.model->skin.valid()) c.bind_vertex_buffer(2, d.model->skin, 0);
                c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                boundModel = d.model;
            }
            c.push_constants(&d.push, sizeof(MeshPush));
            c.draw_indexed(d.indexCount, std::max(1u, d.instanceCount), d.firstIndex, d.prim->vertexOffset, 0);
        }
        if (!chunk.last) return;
        if (cap.opaqueCount >= cap.count) {
            draw_ground(c, pc, groundDraw);   // chão (sem transparentes na lista)
            drawPlanes();
        }
        // Partículas: testam o depth de modelos e planos, não escrevem nele.
        for (u32 k = 0; k < cap.partCount; ++k) {
            const SceneParticleDraw& d = cap.parts[k];
            c.bind_pipeline(d.pipeline);
            c.set_uniforms(d.uniforms, d.uniformBytes);
            if (d.vertices) {
                c.draw(d.vertices, 1, 0);
                continue;
            }
            c.bind_storage_buffer_at(1, d.history);
            c.bind_storage_buffer(d.extras);   // 8.2: inválido = nulo (o shader não lê sem extras.z)
            if (d.texture.valid()) c.bind_texture(0, d.texture, SamplerHandle{d.sampler});
            c.push_constants(d.push, d.pushBytes);
            if (d.meshVertices) {
                c.draw(d.meshVertices, d.instances, 0);
                continue;
            }
            c.bind_index_buffer(d.quad, 0, IndexType::U16);
            c.draw_indexed(6, d.instances, 0, 0, 0);
        }
        };
    };
    for (const PbrChunk& chunk : chunks) {
        const u32 pass = graph.add_raster_pass_depth(chunk.first ? "3d-pbr" : "3d-pbr-parte", PassStage::Scene3D,
            msaa ? colorMs : color, chunk.first ? LoadOp::Clear : LoadOp::Load, Vec4{0, 0, 0, 0}, depth,
            chunk.first ? LoadOp::Clear : LoadOp::Load, chunk.last ? depthOut && !msaa : true, 0.0f, recordPbr(chunk));
        if (pass == kInvalidIndex) { mark_incomplete(__FILE__, __LINE__); return false; }
        pbrPasses.push_back(pass);
    }
    if (chunks.size() > 1) stats_.pbrPassParts += static_cast<u32>(chunks.size());
    for (const u32 pbrPass : pbrPasses) {
    if (passMrt_) graph.set_color1(pbrPass, msaa ? sceneMs : sceneHdr);
    if (msaa) graph.set_resolve(pbrPass, color, passMrt_ ? sceneHdr : FGTexture{}, depthResolved);
    if (shadowTex.valid()) graph.read(pbrPass, shadowTex);
    if (aoTex.valid()) graph.read(pbrPass, aoTex);
    if (localAtlas != shadowTex) graph.read(pbrPass, localAtlas);
    if (cap.probe.valid()) graph.read(pbrPass, cap.probe);   // 1.2.0 F2
    if (cap.bounce.valid()) graph.read(pbrPass, cap.bounce);
    if (cap.behindGlass.valid()) graph.read(pbrPass, cap.behindGlass);
    // 0.3.6: as camadas que cobrem materiais (desenhadas antes, neste grafo).
    {
        std::vector<FGTexture> layerReads;
        for (const SceneInstance& inst : frame.instances)
            for (const SceneMaterialTexture& own : inst.materialTextures)
                if (own.layerImage.valid() && std::find(layerReads.begin(), layerReads.end(), own.layerImage) == layerReads.end()) {
                    layerReads.push_back(own.layerImage);
                    graph.read(pbrPass, own.layerImage);
                }
    }
    ground_reads(graph, pbrPass, groundDraw);   // chão
    for (u32 k = 0; k < planeCount; ++k) {
        graph.read(pbrPass, planeList[k].texture);
        for (u32 n = 0; n < planeList[k].periodic.count; ++n) graph.read(pbrPass, planeList[k].periodic.textures[n]);
        for(u32 n=0;n<planeList[k].extrusion.count;++n)graph.read(pbrPass,planeList[k].extrusion.textures[n]);
    }
    }
    const FGTexture depth1x = depthOut ? (msaa ? depthResolved : depth) : FGTexture{};
    if (outDepth) *outDepth = depth1x;
    // Memória residente: por modelo (instâncias do mesmo asset dividem malha,
    // texturas e materiais — um GpuModel por asset).
    stats_.geometryBytes = stats_.textureBytes = 0;
    for (const auto& [k, e] : models_) {
        if (!e.model) continue;
        stats_.geometryBytes += e.model->geometryBytes;
        stats_.textureBytes += e.model->textureBytes;
    }
    // --- Pós do grupo --------------------------------------------------------
    // Com luz de cena: exposição → bloom → tone map → + 2D. Sem (só planos e
    // partículas): o alvo de exibição já é a saída, como sempre foi.
    // ===== NEBLINA VOLUMÉTRICA COM RAIOS DE LUZ (0.4.6) =========================
    // Meia resolução: marcha pelo raio até o objeto consultando o mapa de
    // sombra do sol (os feixes entre galhos e frestas); depois aplica na cena
    // HDR (cena × transmissão + luz espalhada), antes do DOF e do bloom.
    // ===== REFLEXOS DE TELA (0.4.6) =============================================
    // Meia resolução: marcha do raio refletido na profundidade do pré-passe,
    // cor da cena HDR já iluminada; aplica antes da neblina.
    FGTexture litScene = sceneHdr;
    if (ssrOn && materialTex.valid() && viewDepth.valid() && sceneHdr.valid()) {
        auto ssrPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_ssr_frag, SurfaceFormat::RGBA16F));
        auto ssrApply = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_ssr_apply_frag, SurfaceFormat::RGBA16F));
        Mat4 invProj = Mat4::identity();
        if (!ssrPipe.ok() || !ssrApply.ok() || !rig::inverse(proj, invProj)) {
            mark_incomplete(__FILE__, __LINE__);
        } else {
            const bool exportQuality = !lodHysteresis_;
            const u32 divisor = exportQuality ? 2u : screenEffectDiv_;
            const u32 sw = std::max(1u, width / divisor), sh = std::max(1u, height / divisor);
            struct SsrParams { Mat4 proj, invProj; Vec4 texel, cfg, holdout; } sp{};
            sp.proj = proj;
            sp.invProj = invProj;
            sp.texel = Vec4{1.0f / static_cast<f32>(sw), 1.0f / static_cast<f32>(sh), static_cast<f32>(sw), static_cast<f32>(sh)};
            // Passos; espessura 3% da profundidade; alcance 1,5× a profundidade; força.
            sp.cfg = Vec4{exportQuality ? 48.0f : static_cast<f32>(reflectionSteps_), 0.03f, 1.5f, 1.0f};
            TextureDesc sd;
            sd.width = sw;
            sd.height = sh;
            sd.format = SurfaceFormat::RGBA16F;
            sd.sampled = true;
            sd.renderTarget = true;
            const FGTexture ssr = graph.create_texture("3d-ssr", sd);
            const u64 nearest = shaders_->sampler(CommonSampler::NearestClamp).id;
            const u64 linear = shaders_->sampler(CommonSampler::LinearClamp).id;
            // Objeto com efeitos: nesta cena ele é um recorte, com cor zero, e o
            // raio que o acerta leria preto. Como no reflexo do chão, ele aparece
            // com o material dele, num alvo à parte que só o SSR lê.
            FGTexture holdoutLit{};
            std::vector<std::pair<const SceneBlock*, const SceneBlock*>> holdoutBlocks;
            Draw* holdouts = arena.alloc_array<Draw>(std::max(opaqueCount, 1u));
            u32 holdoutCount = 0;
            for (u32 i = 0; holdouts && i < opaqueCount; ++i) {
                Draw d = list[i];
                if (!d.block || d.block->alpha.z <= 1.5f) continue;
                const SceneBlock* lit = nullptr;
                for (const auto& kv : holdoutBlocks) if (kv.first == d.block) { lit = kv.second; break; }
                if (!lit) {
                    auto* b = static_cast<SceneBlock*>(arena.alloc(sizeof(SceneBlock), 16));
                    if (!b) continue;
                    *b = *d.block;
                    b->alpha.z = 0.0f;
                    if (b->alpha.y > 2.5f) b->alpha.y = 1.0f;   // MASK por cobertura → descarte (1 amostra)
                    b->aoParams.x = 0.0f;
                    b->localAtlas.w = 0.0f;
                    holdoutBlocks.emplace_back(d.block, b);
                    lit = b;
                }
                // ground_reflection_key inverte as faces para o espelho; aqui não há espelho.
                PipelineKey key = ground_reflection_key(groundKey(d));
                key.frontFaceCCW = !key.frontFaceCCW;
                auto pipe = shaders_->pipeline(key);
                if (!pipe.ok()) continue;
                d.block = lit;
                d.pipeline = *pipe;
                holdouts[holdoutCount++] = d;
            }
            if (holdoutCount) {
                TextureDesc hd = sd;
                TextureDesc hz = sd;
                hz.format = SurfaceFormat::Depth32F;
                hz.sampled = false;
                hz.transient = true;
                TextureDesc hm = sd;
                hm.sampled = false;
                const FGTexture display = graph.create_texture("3d-ssr-recorte-exibicao", hm);
                holdoutLit = graph.create_texture("3d-ssr-recorte", hd);
                const FGTexture holdoutDepth = graph.create_texture("3d-ssr-recorte-prof", hz);
                GroundMeshContext x;
                x.white = white_;
                x.flatNormal = flatNormal_;
                x.irradiance = cap.irradiance;
                x.prefiltered = cap.prefiltered;
                x.brdf = cap.brdf;
                x.cubeSampler = cubeSampler_;
                x.linearSampler = cap.linearSampler;
                x.clampSampler = cap.clampSampler;
                x.nearestSampler = cap.nearestSampler;
                x.compareSampler = cap.compareSampler;
                x.shadow = shadowTex;
                x.joints = joints;
                x.morph = morphBuf;
                x.inst = instBuf;
                struct HCap { Draw* draws; u32 count; GroundMeshContext x; } hcap{holdouts, holdoutCount, x};
                const u32 hpass = graph.add_raster_pass_depth("3d-ssr-recorte", PassStage::Scene3D, display, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                                              holdoutDepth, LoadOp::Clear, false, 0.0f, [hcap](PassContext& pc) {
                    ground_record_draws(pc.cmds, pc, hcap.draws, hcap.count, hcap.x, nullptr);
                });
                graph.set_color1(hpass, holdoutLit);
                if (shadowTex.valid()) graph.read(hpass, shadowTex);
                ground_read_layers(graph, hpass, holdouts, holdoutCount);
                sp.holdout.x = 1.0f;
            }
            struct SCap { PipelineHandle p; FGTexture depth, material, scene, holdout; u64 nearest; SsrParams u; }
                scap{*ssrPipe, viewDepth, materialTex, sceneHdr, holdoutLit.valid() ? holdoutLit : sceneHdr, nearest, sp};
            const u32 spass = graph.add_raster_pass("3d-ssr", PassStage::Scene3D, ssr, LoadOp::DontCare, Vec4{},
                                                    [scap](PassContext& pc) {
                pc.cmds.bind_pipeline(scap.p);
                pc.cmds.bind_texture(0, pc.texture(scap.depth), SamplerHandle{scap.nearest});
                pc.cmds.bind_texture(1, pc.texture(scap.material), SamplerHandle{scap.nearest});
                pc.cmds.bind_texture(2, pc.texture(scap.scene), SamplerHandle{scap.nearest});
                pc.cmds.bind_texture(3, pc.texture(scap.holdout), SamplerHandle{scap.nearest});
                pc.cmds.set_uniforms(&scap.u, sizeof(scap.u));
                pc.cmds.draw(3);
            });
            graph.read(spass, viewDepth);
            graph.read(spass, materialTex);
            graph.read(spass, sceneHdr);
            if (holdoutLit.valid()) graph.read(spass, holdoutLit);
            litScene = graph.create_texture("3d-hdr-ssr", graph.desc(sceneHdr));
            // 1.2.4 (item 7): com o traçado de raios a cena já traz o reflexo
            // traçado; o de tela o SUBSTITUI por inteiro onde acerta (antes
            // tirava metade: reflexo dobrado, mais claro, e uma linha onde um
            // acabava e o outro seguia). Sem traçado, a metade de sempre.
            struct ApplyParams { Vec4 cfg; };
            struct RCap { PipelineHandle p; FGTexture scene, ssr; u64 nearest, linear; ApplyParams u; } rcap{
                *ssrApply, sceneHdr, ssr, nearest, linear, ApplyParams{Vec4{cap.probe.valid() ? 1.0f : 0.5f, 0.0f, 0.0f, 0.0f}}};
            const u32 rpass = graph.add_raster_pass("3d-ssr-aplica", PassStage::Scene3D, litScene, LoadOp::DontCare, Vec4{},
                                                    [rcap](PassContext& pc) {
                pc.cmds.bind_pipeline(rcap.p);
                pc.cmds.bind_texture(0, pc.texture(rcap.scene), SamplerHandle{rcap.nearest});
                pc.cmds.bind_texture(1, pc.texture(rcap.ssr), SamplerHandle{rcap.linear});
                pc.cmds.set_uniforms(&rcap.u, sizeof(rcap.u));
                pc.cmds.draw(3);
            });
            graph.read(rpass, sceneHdr);
            graph.read(rpass, ssr);
            stats_.screenReflections = true;
        }
    }

    FGTexture fogScene{};
    if (fogOn && viewDepth.valid() && sceneHdr.valid()) {
        auto volPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_volume_frag, SurfaceFormat::RGBA16F));
        auto applyPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_volume_apply_frag, SurfaceFormat::RGBA16F));
        Mat4 worldFromClip = Mat4::identity();
        if (!volPipe.ok() || !applyPipe.ok() || !rig::inverse(viewProj, worldFromClip)) {
            mark_incomplete(__FILE__, __LINE__);
        } else {
            const bool exportQuality = !lodHysteresis_;
            const u32 divisor = exportQuality ? 2u : screenEffectDiv_;
            const u32 vw = std::max(1u, width / divisor), vh = std::max(1u, height / divisor);
            // O sol: a direcional com sombra (os feixes); sem ela, a primeira direcional.
            i32 sunIndex = shadowLight;
            for (u32 i = 0; sunIndex < 0 && i < frame.lights.size() && i < 4; ++i)
                if (frame.lights[i].kind == LightKindGpu::Directional) sunIndex = static_cast<i32>(i);
            struct VolParams { Mat4 worldFromClip; Mat4 shadowMatrix; Vec4 camera, sun, sunColor, fog, cfg, height;
                               Vec4 localPos[4]; Vec4 localColor[4]; Vec4 localInfo; } vp{};
            // Relatório #20: as luzes de ponto/spot também iluminam a neblina (antes só o sol).
            {
                u32 n = 0;
                for (u32 i = 0; i < frame.lights.size() && n < 4; ++i) {
                    const SceneLight& ll = frame.lights[i];
                    if (ll.kind != LightKindGpu::Point && ll.kind != LightKindGpu::Spot) continue;
                    vp.localPos[n] = Vec4{ll.position, std::max(0.0f, ll.range)};
                    vp.localColor[n] = Vec4{ll.color * ll.intensity, 0.0f};
                    ++n;
                }
                vp.localInfo = Vec4{static_cast<f32>(n), std::max(frame.post.fogRays, 1.0f), 0.0f, 0.0f};
            }
            vp.worldFromClip = worldFromClip;
            vp.shadowMatrix = shadowMatrix;
            vp.camera = Vec4{frame.camera.position, std::max(2000.0f, farthest * 2.5f)};
            if (sunIndex >= 0) {
                const SceneLight& sl = frame.lights[static_cast<usize>(sunIndex)];
                const Vec3 toSun = (Vec3{0, 0, 0} - sl.direction).normalized();
                vp.sun = Vec4{toSun, sunIndex == shadowLight && shadowsOn ? 1.0f : 0.0f};
                vp.sunColor = Vec4{sl.color * sl.intensity, frame.post.fogRays};
            }
            vp.fog = Vec4{frame.post.fogColor * std::max(frame.environment.intensity, 0.0f), frame.post.fogDensity};
            vp.cfg = Vec4{0.6f, shadowBiasDepth + 1e-4f, 1.0f / static_cast<f32>(mapSize),
                         exportQuality ? 40.0f : static_cast<f32>(volumetricSteps_)};
            if (frame.post.fogHeight > 0.0f) {
                vp.height = Vec4{frame.post.fogBaseY, 1.0f / frame.post.fogHeight,
                                 frame.camera.orthographic ? 1.0f : 0.0f, 0.0f};
            }
            TextureDesc vd;
            vd.width = vw;
            vd.height = vh;
            vd.format = SurfaceFormat::RGBA16F;
            vd.sampled = true;
            vd.renderTarget = true;
            const FGTexture vol = graph.create_texture("3d-neblina", vd);
            const u64 nearest = shaders_->sampler(CommonSampler::NearestClamp).id;
            const u64 linear = shaders_->sampler(CommonSampler::LinearClamp).id;
            struct VCap { PipelineHandle p; FGTexture depth, shadow; u64 nearest; VolParams u; } vcap{*volPipe, viewDepth, shadowTex, nearest, vp};
            const u32 vpass = graph.add_raster_pass("3d-neblina", PassStage::Scene3D, vol, LoadOp::DontCare, Vec4{},
                                                    [vcap](PassContext& pc) {
                pc.cmds.bind_pipeline(vcap.p);
                pc.cmds.bind_texture(0, pc.texture(vcap.depth), SamplerHandle{vcap.nearest});
                pc.cmds.bind_texture(1, pc.texture(vcap.shadow), SamplerHandle{vcap.nearest});
                pc.cmds.set_uniforms(&vcap.u, sizeof(vcap.u));
                pc.cmds.draw(3);
            });
            graph.read(vpass, viewDepth);
            graph.read(vpass, shadowTex);
            fogScene = graph.create_texture("3d-hdr-neblina", graph.desc(sceneHdr));
            struct ACap { PipelineHandle p; FGTexture scene, vol; u64 nearest, linear; Vec4 texel; }
                acap{*applyPipe, litScene, vol, nearest, linear, Vec4{1.0f / static_cast<f32>(vw), 1.0f / static_cast<f32>(vh), 0, 0}};
            const u32 apass = graph.add_raster_pass("3d-neblina-aplica", PassStage::Scene3D, fogScene, LoadOp::DontCare, Vec4{},
                                                    [acap](PassContext& pc) {
                pc.cmds.bind_pipeline(acap.p);
                pc.cmds.bind_texture(0, pc.texture(acap.scene), SamplerHandle{acap.nearest});
                pc.cmds.bind_texture(1, pc.texture(acap.vol), SamplerHandle{acap.linear});
                pc.cmds.set_uniforms(&acap.texel, sizeof(acap.texel));
                pc.cmds.draw(3);
            });
            graph.read(apass, litScene);
            graph.read(apass, vol);
            stats_.volumetricFog = true;
        }
    }
    FGTexture display = color, scene = fogScene.valid() ? fogScene : litScene;
    if (dofOn && depth1x.valid() && !build_dof(graph, frame, width, height, display, scene, depth1x)) mark_incomplete(__FILE__, __LINE__);
    // Motion blur 3D por vetores: a velocidade da superfície visível num passe
    // só de geometria (1 amostra, profundidade própria — a do passe PBR é
    // multiamostrada e transitória), depois a reconstrução sobre a imagem já
    // resolvida, antes do bloom/tone map (luz linear, como a acumulação).
    if (velocityOn && (!velocityDraws.empty() || skyPipe.valid())) {
        TextureDesc vd = cd;
        const FGTexture velocity = graph.create_texture("3d-velocidade", vd);
        TextureDesc vdd = cd;
        vdd.format = SurfaceFormat::Depth32F;
        vdd.sampled = false;
        vdd.transient = true;
        const FGTexture velocityDepth = graph.create_texture("3d-velocidade-prof", vdd);
        const u32 vn = static_cast<u32>(velocityDraws.size());
        VelocityDraw* vlist = vn ? arena.alloc_array<VelocityDraw>(vn) : nullptr;
        if (vn && !vlist) return false;
        if (vn) std::copy(velocityDraws.begin(), velocityDraws.end(), vlist);
        stats_.velocityDraws += vn;
        // Fundo visível: a velocidade da rotação da câmera (ponto no infinito).
        struct SkyVelocity { Mat4 begin, end; Vec4 target; } skyVelocity{};
        PipelineHandle skyVelocityPipe{};
        if (skyPipe.valid()) {
            const bool ok = velocity_sky_reprojection(frame.velocity.viewProjCenter, frame.velocity.viewProjBegin, skyVelocity.begin)
                         && velocity_sky_reprojection(frame.velocity.viewProjCenter, frame.velocity.viewProjEnd, skyVelocity.end);
            skyVelocity.target = Vec4{static_cast<f32>(width) * 0.5f, static_cast<f32>(height) * 0.5f, velocityLimit, 0};
            auto key = PipelineKey::fullscreen(ShaderId::scene3d_motion_vectors_sky_frag, SurfaceFormat::RGBA16F);
            key.hasDepth = true;
            key.depthFormat = SurfaceFormat::Depth32F;
            auto pipe = shaders_->pipeline(key);
            if (ok && pipe.ok()) skyVelocityPipe = *pipe;
            else mark_incomplete(__FILE__, __LINE__);
        }
        struct VCap {
            VelocityDraw* draws;
            u32 count;
            BufferHandle joints, morph;
            PipelineHandle sky;
            SkyVelocity skyU;
        } vcap{vlist, vn, joints, morphBuf, skyVelocityPipe, skyVelocity};
        graph.add_raster_pass_depth("3d-velocidade", PassStage::Scene3D, velocity, LoadOp::Clear, Vec4{0, 0, 0, 0},
                                    velocityDepth, LoadOp::Clear, false, 0.0f, [vcap](PassContext& pc) {
            CommandList& c = pc.cmds;
            if (vcap.sky.valid()) {
                c.bind_pipeline(vcap.sky);
                c.set_uniforms(&vcap.skyU, sizeof(vcap.skyU));
                c.draw(3);
            }
            PipelineHandle bound{};
            for (u32 i = 0; i < vcap.count; ++i) {
                const VelocityDraw& d = vcap.draws[i];
                if (!(d.pipeline == bound)) { c.bind_pipeline(d.pipeline); bound = d.pipeline; }
                c.bind_texture(0, d.base, d.sampler);
                if (d.skinned) c.bind_storage_buffer(vcap.joints);
                if (d.morph) {
                    c.bind_vertex_buffer(0, vcap.morph, d.morphPos);
                    c.bind_vertex_buffer(1, vcap.morph, d.morphShade);
                    if (d.model->skin.valid())
                        c.bind_vertex_buffer(2, d.model->skin, static_cast<u64>(d.prim->vertexOffset) * sizeof(SkinVertex));
                } else {
                    c.bind_vertex_buffer(0, d.model->positions, 0);
                    c.bind_vertex_buffer(1, d.model->shading, 0);
                    if (d.model->skin.valid()) c.bind_vertex_buffer(2, d.model->skin, 0);
                }
                c.bind_index_buffer(d.model->indices, 0, d.model->indexType);
                c.set_uniforms(d.block, sizeof(VelocityBlock));
                c.push_constants(&d.push, sizeof(VelocityPush));
                c.draw_indexed(d.indexCount, 1, d.firstIndex, d.morph ? 0 : d.prim->vertexOffset, 0);
            }
        });
        if (build_velocity_reconstruct(graph, width, height, display, scene, velocity)) ++stats_.velocityGroups;
        else mark_incomplete(__FILE__, __LINE__);
    }
    if (outExposureHdr) {
        *outExposureHdr = scene;
        outColor = display;
        return true;
    }
    // Unlit surfaces write exactly zero RGB to HDR. Without any lit model,
    // sky, floor, planes or particles, the bloom pyramid filters only zeros.
    // Tone mapping and clamping still run, preserving the display result.
    // Unlit meshes, 2D planes and particles write black RGB to the HDR
    // attachment. Their display colors still pass through unchanged; only
    // lit meshes, the sky and the floor can feed the bloom pyramid.
    bool bloomHasRadiance = frame.environment.showBackground || frame.floor.mode != 0;
    // Cartoon (toon) é cor de exibição como o unlit: não acende o bloom.
    for (const auto& draw : opaque) bloomHasRadiance |= !draw.material->factors.unlit && !draw.material->factors.toon;
    for (const auto& draw : blended) bloomHasRadiance |= !draw.material->factors.unlit && !draw.material->factors.toon;
    outColor = finish_exposure(graph, frame, width, height, display, scene, bloomHasRadiance);
    return outColor.valid();
}

FGTexture SceneRenderer::finish_exposure(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                                        FGTexture display, FGTexture scene, bool bloomHasRadiance) noexcept {
    FGTexture result = scene.valid() ? build_post(graph, frame, width, height, display, scene, bloomHasRadiance) : display;
    if (!result.valid()) { mark_incomplete(__FILE__, __LINE__); result = display; }
    // Sem MSAA (GLES, nível BAIXO): FXAA na imagem já em espaço de exibição.
    // FXAA: nível BAIXO, ou o aparelho não tem o MSAA pedido (GLES).
    if (passSamples_ <= 1 && (postFxaa_ || postMsaa_ > 1) && antialias_) {
        const FGTexture aa = build_fxaa(graph, width, height, result);
        if (aa.valid()) result = aa;
        else mark_incomplete(__FILE__, __LINE__);
    }
    return result;
}

FGTexture SceneRenderer::build_post(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                                    FGTexture display, FGTexture scene, bool bloomHasRadiance) noexcept {
    const u64 linearClamp = shaders_->sampler(CommonSampler::LinearClamp).id;
    auto tonemapPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_tonemap_frag, SurfaceFormat::RGBA16F));
    if (!tonemapPipe.ok()) return FGTexture{};
    const f32 exposure = std::clamp(frame.environment.exposure, 0.01f, 64.0f);

    // --- Bloom (Jimenez 2014): descida de 13 amostras a partir de 1/div da
    // resolução (o primeiro nível já decodifica, expõe, aplica o limiar e a
    // média de Karis), subida em tenda somada nível a nível. -----------------
    const ScenePost& post = frame.post;
    const f32 intensity = std::clamp(post.bloomIntensity, 0.0f, 4.0f);
    const bool bloomOn = post.bloom && intensity > 0.0f && bloomHasRadiance;
    constexpr u32 kMaxLevels = 8;
    FGTexture levels[kMaxLevels]{};
    u32 lw[kMaxLevels]{}, lh[kMaxLevels]{};
    u32 levelCount = 0;
    if (bloomOn) {
        auto downPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_bloom_down_frag, SurfaceFormat::RGBA16F));
        auto upPipe = shaders_->pipeline(PipelineKey::graphics(ShaderId::common_fullscreen_vert, ShaderId::scene3d_post_bloom_up_frag,
                                                               SurfaceFormat::RGBA16F, true, BlendMode::Add));
        if (!downPipe.ok() || !upPipe.ok()) mark_incomplete(__FILE__, __LINE__);
        if (downPipe.ok() && upPipe.ok()) {
            u32 w = std::max(1u, width / bloomDiv_), h = std::max(1u, height / bloomDiv_);
            const u32 want = std::min(bloomLevels_, kMaxLevels);
            // Para quando o menor lado fica abaixo de 4 px: nível que não tem
            // mais o que espalhar só custa um passe.
            while (levelCount < want && std::min(w, h) >= 4) {
                TextureDesc d;
                d.width = w;
                d.height = h;
                d.format = SurfaceFormat::RGBA16F;
                d.sampled = true;
                d.renderTarget = true;
                levels[levelCount] = graph.create_texture("3d-bloom", d);
                lw[levelCount] = w;
                lh[levelCount] = h;
                ++levelCount;
                w = std::max(1u, w / 2);
                h = std::max(1u, h / 2);
            }
            struct DownParams { Vec4 texel; Vec4 cfg; };
            for (u32 i = 0; i < levelCount; ++i) {
                const bool first = i == 0;
                const FGTexture src = first ? scene : levels[i - 1];
                const f32 sw = static_cast<f32>(first ? width : lw[i - 1]);
                const f32 sh = static_cast<f32>(first ? height : lh[i - 1]);
                const f32 threshold = std::max(0.0f, post.bloomThreshold);
                const DownParams params{Vec4{1.0f / sw, 1.0f / sh, first ? 1.0f : 0.0f, threshold},
                                        Vec4{std::max(threshold * 0.2f, 1e-3f), exposure, 0, 0}};
                struct Cap { PipelineHandle p; FGTexture src; u64 sampler; DownParams u; } cap{*downPipe, src, linearClamp, params};
                const u32 pass = graph.add_raster_pass("3d-bloom-desce", PassStage::PostProcess, levels[i], LoadOp::DontCare,
                                                       Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                    pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
                    pc.cmds.draw(3);
                });
                graph.read(pass, src);
            }
            for (u32 i = levelCount; i-- > 1;) {
                const Vec4 texel{1.0f / static_cast<f32>(lw[i]), 1.0f / static_cast<f32>(lh[i]), 1.0f, 0.0f};
                struct Cap { PipelineHandle p; FGTexture src; u64 sampler; Vec4 u; } cap{*upPipe, levels[i], linearClamp, texel};
                const u32 pass = graph.add_raster_pass("3d-bloom-sobe", PassStage::PostProcess, levels[i - 1], LoadOp::Load,
                                                       Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
                    pc.cmds.bind_pipeline(cap.p);
                    pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
                    pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
                    pc.cmds.draw(3);
                });
                graph.read(pass, levels[i]);
            }
        }
    }

    // --- Tone map + 2D -------------------------------------------------------
    // Força do bloom: com limiar (o padrão, 1,25 com joelho de 20%: só a luz
    // HDR de verdade — farol, emissivo, reflexo do sol — espalha; a pintura
    // difusa perto de 1 não ganha halo), soma de intensidade/10 (0,6 → 6%).
    // Sem limiar, mistura conservadora de intensidade/15 (0,6 → 4%, estilo
    // COD/Unreal: tudo espalha um pouco).
    const bool additive = post.bloomThreshold > 0.0f;
    const f32 mode = levelCount ? (additive ? 2.0f : 1.0f) : 0.0f;
    const f32 strength = additive ? intensity * 0.1f : std::min(intensity / 15.0f, 1.0f);
    struct ToneParams { Vec4 cfg; Vec4 bloom; };
    const ToneParams tp{Vec4{exposure, strength, mode, static_cast<f32>(std::min(post.toneMapper, 5u))},
                        Vec4{levelCount ? 1.0f / static_cast<f32>(levelCount) : 0.0f, 0, 0, 0}};
    TextureDesc od;
    od.width = width;
    od.height = height;
    od.format = SurfaceFormat::RGBA16F;
    od.sampled = true;
    od.renderTarget = true;
    const FGTexture out = graph.create_texture("3d-saida", od);
    const FGTexture bloom = levelCount ? levels[0] : display;
    struct Cap { PipelineHandle p; FGTexture scene, display, bloom; u64 sampler; ToneParams u; }
        cap{*tonemapPipe, scene, display, bloom, linearClamp, tp};
    const u32 pass = graph.add_raster_pass("3d-tonemap", PassStage::PostProcess, out, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                                           [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        pc.cmds.bind_texture(0, pc.texture(cap.scene), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(1, pc.texture(cap.display), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(2, pc.texture(cap.bloom), SamplerHandle{cap.sampler});
        pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
        pc.cmds.draw(3);
    });
    graph.read(pass, scene);
    graph.read(pass, display);
    if (levelCount) graph.read(pass, levels[0]);
    return out;
}

bool SceneRenderer::build_dof(FrameGraph& graph, const SceneFrame& frame, u32 width, u32 height,
                              FGTexture& display, FGTexture& scene, FGTexture depth) noexcept {
    const DofLens lens = dof_lens(frame.camera, height);
    if (!lens.active() || !depth.valid() || !scene.valid() || !display.valid()) return false;
    auto cocPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_dof_coc_frag, SurfaceFormat::RGBA16F));
    PipelineKey key = PipelineKey::fullscreen(ShaderId::scene3d_post_dof_frag, SurfaceFormat::RGBA16F);
    key.hasColor1 = true;
    auto pipe = shaders_->pipeline(key);
    if (!pipe.ok() || !cocPipe.ok()) return false;
    TextureDesc d;
    d.width = width;
    d.height = height;
    d.format = SurfaceFormat::RGBA16F;
    d.sampled = true;
    d.renderTarget = true;
    const FGTexture coc = graph.create_texture("3d-dof-coc", d);
    const FGTexture outDisplay = graph.create_texture("3d-dof-2d", d);
    const FGTexture outScene = graph.create_texture("3d-dof-hdr", d);
    const u64 nearest = shaders_->sampler(CommonSampler::NearestClamp).id;
    const Vec4 texel{1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), lens.maxRadius, 0.0f};
    // 1) Raio do círculo de confusão por pixel (profundidade mais perto do 3×3).
    {
        struct Params { Vec4 texel; Vec4 lens; };
        const Params u{texel, Vec4{lens.cocScale, lens.focusOverNear, 0, 0}};
        struct Cap { PipelineHandle p; FGTexture depth; u64 sampler; Params u; } cap{*cocPipe, depth, nearest, u};
        const u32 pass = graph.add_raster_pass("3d-dof-coc", PassStage::PostProcess, coc, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                                               [cap](PassContext& pc) {
            pc.cmds.bind_pipeline(cap.p);
            pc.cmds.bind_texture(0, pc.texture(cap.depth), SamplerHandle{cap.sampler});
            pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
            pc.cmds.draw(3);
        });
        graph.read(pass, depth);
    }
    // 2) Gather no disco. Amostras: ~1 a cada 9 px² do maior disco (passo
    // ~3 px), no teto do nível (preview poucas, export muitas).
    const u32 taps = std::clamp(static_cast<u32>(lens.maxRadius * lens.maxRadius * 0.35f), 8u, std::max(8u, dofTaps_));
    const Vec4 u{texel.x, texel.y, texel.z, static_cast<f32>(taps)};
    struct Cap { PipelineHandle p; FGTexture scene, display, coc; u64 sampler; Vec4 u; }
        cap{*pipe, scene, display, coc, nearest, u};
    const u32 pass = graph.add_raster_pass("3d-dof", PassStage::PostProcess, outDisplay, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                                           [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        pc.cmds.bind_texture(0, pc.texture(cap.scene), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(1, pc.texture(cap.display), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(2, pc.texture(cap.coc), SamplerHandle{cap.sampler});
        pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
        pc.cmds.draw(3);
    });
    graph.set_color1(pass, outScene);
    graph.read(pass, scene);
    graph.read(pass, display);
    graph.read(pass, coc);
    display = outDisplay;
    scene = outScene;
    return true;
}

bool velocity_sky_reprojection(const Mat4& center, const Mat4& to, Mat4& out) noexcept {
    // A (3×3, linhas x, y, w; colunas 0..2): (x·w, y·w, w) = A·d para a
    // direção d de um ponto no infinito (w = 0 apaga a translação).
    auto part = [](const Mat4& m, int row, int col) {
        const Vec4& c = m.col[col];
        return row == 0 ? c.x : row == 1 ? c.y : c.w;
    };
    f64 a[3][3], b[3][3];
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) { a[r][c] = part(center, r, c); b[r][c] = part(to, r, c); }
    const f64 det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1])
                  - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0])
                  + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!std::isfinite(det) || std::fabs(det) < 1e-30) return false;
    f64 inv[3][3];
    inv[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det;
    inv[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
    inv[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
    inv[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det;
    inv[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
    inv[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
    inv[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det;
    inv[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
    inv[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
    out = Mat4::identity();
    for (int c = 0; c < 3; ++c) {
        f32 v[3];
        for (int r = 0; r < 3; ++r) v[r] = static_cast<f32>(b[r][0] * inv[0][c] + b[r][1] * inv[1][c] + b[r][2] * inv[2][c]);
        out.col[c] = Vec4{v[0], v[1], v[2], 0.0f};
    }
    out.col[3] = Vec4{0, 0, 0, 1};
    return std::isfinite(out.col[0].x) && std::isfinite(out.col[1].y) && std::isfinite(out.col[2].z);
}

PipelineKey SceneRenderer::velocity_key(bool skinned, bool doubleSided, bool frontFaceCCW) const noexcept {
    PipelineKey k = PipelineKey::graphics(skinned ? ShaderId::scene3d_motion_vectors_skinned_vert : ShaderId::scene3d_motion_vectors_vert,
                                          ShaderId::scene3d_motion_vectors_frag, SurfaceFormat::RGBA16F);
    k.mesh = skinned ? MeshLayout::Skinned : MeshLayout::Static;
    k.hasDepth = true;
    k.depthTest = true;
    k.depthWrite = true;
    k.depthCompare = CompareOp::GreaterOrEqual;   // Z reverso, como o passe PBR
    k.depthFormat = SurfaceFormat::Depth32F;
    k.cull = doubleSided ? CullMode::None : CullMode::Back;
    k.frontFaceCCW = frontFaceCCW;
    return k;
}

bool SceneRenderer::build_velocity_reconstruct(FrameGraph& graph, u32 width, u32 height, FGTexture& display,
                                               FGTexture& scene, FGTexture velocity) noexcept {
    if (!display.valid() || !scene.valid() || !velocity.valid()) return false;
    auto tilePipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_motion_tile_max_frag, SurfaceFormat::RGBA16F));
    auto neighborPipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_motion_neighbor_max_frag, SurfaceFormat::RGBA16F));
    PipelineKey rkey = PipelineKey::fullscreen(ShaderId::scene3d_motion_reconstruct_frag, SurfaceFormat::RGBA16F);
    rkey.hasColor1 = true;
    auto reconstructPipe = shaders_->pipeline(rkey);
    if (!tilePipe.ok() || !neighborPipe.ok() || !reconstructPipe.ok()) return false;
    const u32 k = velocity_tile_size(width, height);
    const u32 tw = (width + k - 1) / k, th = (height + k - 1) / k;
    TextureDesc d;
    d.format = SurfaceFormat::RGBA16F;
    d.sampled = true;
    d.renderTarget = true;
    d.width = tw; d.height = height;
    const FGTexture rows = graph.create_texture("3d-vel-bloco-h", d);
    d.height = th;
    const FGTexture tiles = graph.create_texture("3d-vel-bloco", d);
    const FGTexture neighbors = graph.create_texture("3d-vel-vizinhos", d);
    d.width = width; d.height = height;
    const FGTexture outDisplay = graph.create_texture("3d-vel-2d", d);
    const FGTexture outScene = graph.create_texture("3d-vel-hdr", d);
    const u64 nearest = shaders_->sampler(CommonSampler::NearestClamp).id;
    struct Cap { PipelineHandle p; FGTexture src; u64 sampler; Vec4 u; };
    auto reduce = [&](const char* name, PipelineHandle pipe, FGTexture target, FGTexture src, Vec4 u) {
        const Cap cap{pipe, src, nearest, u};
        const u32 pass = graph.add_raster_pass(name, PassStage::PostProcess, target, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                                               [cap](PassContext& pc) {
            pc.cmds.bind_pipeline(cap.p);
            pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
            pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
            pc.cmds.draw(3);
        });
        graph.read(pass, src);
    };
    const f32 kf = static_cast<f32>(k);
    reduce("3d-vel-bloco-h", *tilePipe, rows, velocity, Vec4{kf, 0, static_cast<f32>(width), static_cast<f32>(height)});
    reduce("3d-vel-bloco-v", *tilePipe, tiles, rows, Vec4{kf, 1, static_cast<f32>(tw), static_cast<f32>(height)});
    reduce("3d-vel-vizinhos", *neighborPipe, neighbors, tiles, Vec4{static_cast<f32>(tw), static_cast<f32>(th), 0, 0});
    // Teto de amostras por pixel: o mesmo no preview e no export (o custo é
    // um passe de tela cheia; a escala do preview já reduz os pixels).
    constexpr f32 kMaxTaps = 32.0f;
    constexpr f32 kSoftDepth = 0.02f;     // 2% da distância: a mesma superfície
    constexpr f32 kTapsPerPixel = 0.5f;   // uma amostra a cada 2 px de rastro
    struct Params { Vec4 cfg; Vec4 shape; };
    struct RCap { PipelineHandle p; FGTexture scene, display, velocity, neighbors; u64 sampler; Params u; } cap{
        *reconstructPipe, scene, display, velocity, neighbors, nearest,
        Params{Vec4{kf, kMaxTaps, static_cast<f32>(width), static_cast<f32>(height)}, Vec4{kSoftDepth, kTapsPerPixel, 0, 0}}};
    const u32 pass = graph.add_raster_pass("3d-vel-reconstrucao", PassStage::PostProcess, outDisplay, LoadOp::DontCare,
                                           Vec4{0, 0, 0, 0}, [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        pc.cmds.bind_texture(0, pc.texture(cap.scene), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(1, pc.texture(cap.display), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(2, pc.texture(cap.velocity), SamplerHandle{cap.sampler});
        pc.cmds.bind_texture(3, pc.texture(cap.neighbors), SamplerHandle{cap.sampler});
        pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
        pc.cmds.draw(3);
    });
    graph.set_color1(pass, outScene);
    graph.read(pass, scene);
    graph.read(pass, display);
    graph.read(pass, velocity);
    graph.read(pass, neighbors);
    display = outDisplay;
    scene = outScene;
    return true;
}

FGTexture SceneRenderer::build_fxaa(FrameGraph& graph, u32 width, u32 height, FGTexture src) noexcept {
    auto pipe = shaders_->pipeline(PipelineKey::fullscreen(ShaderId::scene3d_post_fxaa_frag, SurfaceFormat::RGBA16F));
    if (!pipe.ok()) return FGTexture{};
    TextureDesc d;
    d.width = width;
    d.height = height;
    d.format = SurfaceFormat::RGBA16F;
    d.sampled = true;
    d.renderTarget = true;
    const FGTexture out = graph.create_texture("3d-fxaa", d);
    // Subpixel 0,75 e limiar 0,125: o "alta qualidade" do FXAA 3.11.
    const Vec4 params{1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), 0.75f, 0.125f};
    struct Cap { PipelineHandle p; FGTexture src; u64 sampler; Vec4 u; }
        cap{*pipe, src, shaders_->sampler(CommonSampler::LinearClamp).id, params};
    const u32 pass = graph.add_raster_pass("3d-fxaa", PassStage::PostProcess, out, LoadOp::DontCare, Vec4{0, 0, 0, 0},
                                           [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.p);
        pc.cmds.bind_texture(0, pc.texture(cap.src), SamplerHandle{cap.sampler});
        pc.cmds.set_uniforms(&cap.u, sizeof(cap.u));
        pc.cmds.draw(3);
    });
    graph.read(pass, src);
    return out;
}

} // namespace aurea::scene3d
