#include "aurea/effects/EffectGraph.hpp"
#include "aurea/effects/EffectChainSource.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/timeline/Composition.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>

namespace aurea {

namespace {
/// Ponto relativo gravado na caixa da camada → plano em que os efeitos rodam
/// (ver LayerPlacement::relativeScale). Fora do Copiar fundo não muda nada.
ParamValue placed_param(ParamValue value, const ParamSpec& def, const LayerPlacement& placement) noexcept {
    if (def.type == ParamType::Point2D && (def.flags & kParamRelative) != 0) {
        value.v[0] = value.v[0] * placement.relativeScale.x + placement.relativeBias.x;
        value.v[1] = value.v[1] * placement.relativeScale.y + placement.relativeBias.y;
    }
    return value;
}
} // namespace

// =============================================================================
// Utilidades de Effect.hpp
// =============================================================================
Rect visible_layer_rect(const LayerPlacement& pl) noexcept {
    // compFromLayer includes camera projection for planes in the 3D scene.
    // Full-input readers retain their entire source domain.
    if (pl.preserveFullExtent) return Rect{0, 0, 0, 0};
    if (pl.inScene3d || std::fabs(pl.compFromLayer.col[0].w) > 1e-9f
        || std::fabs(pl.compFromLayer.col[1].w) > 1e-9f) {
        // Invert the projected plane at the four viewport corners. A horizon
        // crossing the viewport has an unbounded preimage and stays uncropped.
        const Mat4& matrix = pl.compFromLayer;
        if (!pl.compWidth || !pl.compHeight) return {};
        f64 minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
        for (const f64 y : {0.0, static_cast<f64>(pl.compHeight)})
            for (const f64 x : {0.0, static_cast<f64>(pl.compWidth)}) {
                const f64 a = matrix.col[0].x - x * matrix.col[0].w;
                const f64 b = matrix.col[0].y - y * matrix.col[0].w;
                const f64 c = matrix.col[1].x - x * matrix.col[1].w;
                const f64 d = matrix.col[1].y - y * matrix.col[1].w;
                const f64 tx = x * matrix.col[3].w - matrix.col[3].x;
                const f64 ty = y * matrix.col[3].w - matrix.col[3].y;
                const f64 determinant = a * d - b * c;
                if (!std::isfinite(determinant) || std::fabs(determinant) < 1e-12) return {};
                const f64 localX = (d * tx - c * ty) / determinant;
                const f64 localY = (a * ty - b * tx) / determinant;
                const f64 depth = matrix.col[0].w * localX + matrix.col[1].w * localY + matrix.col[3].w;
                if (!std::isfinite(localX) || !std::isfinite(localY) || !(depth > 1e-6)) return {};
                minX = std::min(minX, localX); maxX = std::max(maxX, localX);
                minY = std::min(minY, localY); maxY = std::max(maxY, localY);
            }
        return Rect{static_cast<f32>(minX), static_cast<f32>(minY),
                    static_cast<f32>(maxX - minX), static_cast<f32>(maxY - minY)};
    }
    // Parte 2D afim de comp←layer: x' = a x + c y + tx ; y' = b x + d y + ty.
    const Mat4& m = pl.compFromLayer;
    const f32 a = m.col[0].x, b = m.col[0].y;
    const f32 c = m.col[1].x, d = m.col[1].y;
    const f32 tx = m.col[3].x, ty = m.col[3].y;
    const f32 det = a * d - b * c;
    if (std::fabs(det) < 1e-12f || pl.compWidth == 0 || pl.compHeight == 0) return Rect{0, 0, 0, 0};
    const f32 inv = 1.0f / det;

    const f32 cw = static_cast<f32>(pl.compWidth);
    const f32 ch = static_cast<f32>(pl.compHeight);
    const Rect viewport = pl.exposureViewport.w > 0.f && pl.exposureViewport.h > 0.f
        ? pl.exposureViewport : Rect{0, 0, cw, ch};
    f32 minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    for (const Vec2 q : {Vec2{viewport.x, viewport.y}, Vec2{viewport.x + viewport.w, viewport.y},
                         Vec2{viewport.x, viewport.y + viewport.h}, Vec2{viewport.x + viewport.w, viewport.y + viewport.h}}) {
        const f32 qx = q.x - tx, qy = q.y - ty;
        const f32 lx = ( d * qx - c * qy) * inv;
        const f32 ly = (-b * qx + a * qy) * inv;
        minX = std::min(minX, lx); maxX = std::max(maxX, lx);
        minY = std::min(minY, ly); maxY = std::max(maxY, ly);
    }
    return Rect{minX, minY, maxX - minX, maxY - minY};
}

FGTexture EffectBuildContext::texture(const char* name, u32 width, u32 height) noexcept {
    TextureDesc d;
    d.width = std::max(1u, width);
    d.height = std::max(1u, height);
    d.format = workFormat_;
    d.sampled = true;
    d.renderTarget = true;
    return graph_.create_texture(name, d);
}

namespace {
/// A camada antes dos efeitos da cadeia em montagem (ver EffectChainSource.hpp).
/// Por thread e amarrada ao contexto: duas montagens em threads diferentes não
/// se veem, e uma cadeia montada dentro de outra devolve a de fora ao terminar.
struct ChainSourceSlot {
    const EffectBuildContext* ctx = nullptr;
    LayerImage image{};
};
thread_local ChainSourceSlot t_chainSource;

class ChainSourceScope {
public:
    explicit ChainSourceScope(const EffectBuildContext& ctx) noexcept : saved_(t_chainSource) {
        t_chainSource = ChainSourceSlot{&ctx, LayerImage{}};
    }
    ~ChainSourceScope() { t_chainSource = saved_; }
    ChainSourceScope(const ChainSourceScope&) = delete;
    ChainSourceScope& operator=(const ChainSourceScope&) = delete;
    static void set(const LayerImage& image) noexcept { t_chainSource.image = image; }

private:
    ChainSourceSlot saved_;
};
} // namespace

const LayerImage* effect_chain_source(const EffectBuildContext& ctx) noexcept {
    return t_chainSource.ctx == &ctx && t_chainSource.image.valid() ? &t_chainSource.image : nullptr;
}

const LayerImage* EffectBuildContext::layer_input(u64 layer, bool sourceOnly) const noexcept {
    if (!layer) return nullptr;
    const LayerId want = LayerId::unpack(layer);
    for (const LayerInput& in : layerInputs_) {
        if (in.sourceOnly != sourceOnly || !in.image.valid()) continue;
        if (in.layer == layer) return &in.image;
        // Pré-composição: o renderer troca a parte alta do índice pelo sal
        // (0x40000000 | sal << 16 | índice & 0xFFFF); a geração fica.
        const LayerId got = LayerId::unpack(in.layer);
        if ((got.index & 0x40000000u) && got.generation == want.generation
            && (got.index & 0xFFFFu) == (want.index & 0xFFFFu)) return &in.image;
    }
    return nullptr;
}

void EffectBuildContext::region_size(const Rect& region, f32 texelScale, u32& outW, u32& outH) const noexcept {
    f32 w = std::max(1.0f, std::ceil(region.w * texelScale - 1e-3f));
    f32 h = std::max(1.0f, std::ceil(region.h * texelScale - 1e-3f));
    const f32 limit = static_cast<f32>(maxTexture_);
    const f32 biggest = std::max(w, h);
    if (biggest > limit) {
        const f32 k = limit / biggest;
        w = std::max(1.0f, std::floor(w * k));
        h = std::max(1.0f, std::floor(h * k));
    }
    outW = static_cast<u32>(w);
    outH = static_cast<u32>(h);
}

Vec4 EffectBuildContext::uv_map(const Rect& out, const Rect& in) noexcept {
    const f32 iw = in.w > 0 ? in.w : 1.0f;
    const f32 ih = in.h > 0 ? in.h : 1.0f;
    return Vec4{out.w / iw, out.h / ih, (out.x - in.x) / iw, (out.y - in.y) / ih};
}

u32 EffectBuildContext::fullscreen_pass(const char* name, PassStage stage, FGTexture target,
                                        ShaderId fragment, std::initializer_list<PassTexture> textures,
                                        const void* uniforms, u32 uniformBytes, LoadOp load) noexcept {
    auto pipe = shaders_.pipeline(PipelineKey::fullscreen(fragment, graph_.desc(target).format));
    if (!pipe.ok()) {
        resources_.effect_failure(pipe.status());
        return kInvalidIndex;
    }

    void* u = nullptr;
    if (uniforms && uniformBytes) {
        u = arena_.alloc(uniformBytes, 16);
        if (!u) {
            resources_.effect_failure(Status{Errc::OutOfMemory, "effect uniform allocation failed"});
            return kInvalidIndex;
        }
        std::memcpy(u, uniforms, uniformBytes);
    }

    // Passes de efeito leem no máximo 4 texturas; a captura fica pequena o
    // bastante para o InplaceFunction (sem alocação por passe).
    constexpr u32 kEffectTextures = 4;
    struct Bind { FGTexture graph; u64 raw; u64 sampler; };
    struct Capture {
        PipelineHandle pipeline;
        Bind binds[kEffectTextures];
        u32 count;
        const void* uniforms;
        u32 uniformBytes;
    } cap{};
    cap.pipeline = *pipe;
    cap.uniforms = u;
    cap.uniformBytes = uniformBytes;
    for (const PassTexture& t : textures) {
        if (cap.count >= kEffectTextures) break;
        cap.binds[cap.count++] = Bind{t.graph, t.raw.id, shaders_.sampler(t.sampler).id};
    }

    const u32 pass = graph_.add_raster_pass(name, stage, target, load, Vec4{0, 0, 0, 0},
        [cap](PassContext& pc) {
            pc.cmds.bind_pipeline(cap.pipeline);
            for (u32 i = 0; i < cap.count; ++i) {
                const Bind& b = cap.binds[i];
                const TextureHandle tex = b.graph.valid() ? pc.texture(b.graph) : TextureHandle{b.raw};
                if (tex.valid()) pc.cmds.bind_texture(i, tex, SamplerHandle{b.sampler});
            }
            if (cap.uniforms) pc.cmds.set_uniforms(cap.uniforms, cap.uniformBytes);
            pc.cmds.draw(3);
        });
    for (const PassTexture& t : textures) {
        if (t.graph.valid()) graph_.read(pass, t.graph);
    }
    return pass;
}

u32 EffectBuildContext::fullscreen_pass(const char* name, PassStage stage, FGTexture target, ShaderId fragment,
                                        const PassTexture* textures, u32 textureCount,
                                        const void* uniforms, u32 uniformBytes, LoadOp load, BufferHandle storage) noexcept {
    if (textureCount > binding::kTextureSlots || (textureCount && !textures)) {
        resources_.effect_failure(Status{Errc::InvalidArgument, "effect texture bindings are invalid"});
        return kInvalidIndex;
    }
    auto pipe = shaders_.pipeline(PipelineKey::fullscreen(fragment, graph_.desc(target).format));
    if (!pipe.ok()) {
        resources_.effect_failure(pipe.status());
        return kInvalidIndex;
    }
    void* u = nullptr;
    if (uniforms && uniformBytes) {
        u = arena_.alloc(uniformBytes, 16);
        if (!u) {
            resources_.effect_failure(Status{Errc::OutOfMemory, "effect uniform allocation failed"});
            return kInvalidIndex;
        }
        std::memcpy(u, uniforms, uniformBytes);
    }
    // As amarrações ficam na arena do frame (vivas até a execução do grafo):
    // a captura do passe guarda só o ponteiro e cabe no InplaceFunction.
    struct Bind { FGTexture graph; u64 raw; u64 sampler; };
    Bind* binds = textureCount ? static_cast<Bind*>(arena_.alloc(sizeof(Bind) * textureCount, alignof(Bind))) : nullptr;
    if (textureCount && !binds) {
        resources_.effect_failure(Status{Errc::OutOfMemory, "effect texture binding allocation failed"});
        return kInvalidIndex;
    }
    for (u32 i = 0; i < textureCount; ++i)
        binds[i] = Bind{textures[i].graph, textures[i].raw.id, shaders_.sampler(textures[i].sampler).id};
    struct Capture {
        PipelineHandle pipeline;
        const Bind* binds;
        u32 count;
        const void* uniforms;
        u32 uniformBytes;
    } cap{*pipe, binds, textureCount, u, uniformBytes};
    const u32 pass = graph_.add_raster_pass(name, stage, target, load, Vec4{0, 0, 0, 0},
        [cap, storage](PassContext& pc) {
            pc.cmds.bind_pipeline(cap.pipeline);
            if (storage.valid()) pc.cmds.bind_storage_buffer(storage);
            for (u32 i = 0; i < cap.count; ++i) {
                const Bind& b = cap.binds[i];
                const TextureHandle tex = b.graph.valid() ? pc.texture(b.graph) : TextureHandle{b.raw};
                if (tex.valid()) pc.cmds.bind_texture(i, tex, SamplerHandle{b.sampler});
            }
            if (cap.uniforms) pc.cmds.set_uniforms(cap.uniforms, cap.uniformBytes);
            pc.cmds.draw(3);
        });
    for (u32 i = 0; i < textureCount; ++i)
        if (textures[i].graph.valid()) graph_.read(pass, textures[i].graph);
    return pass;
}

namespace {
/// O passe de geometria dos efeitos. `samples` > 1 desenha em alvos
/// multiamostrados transitórios e resolve em `target` no fim do passe.
u32 add_geometry_pass(FrameGraph& graph_, ShaderLibrary& shaders_, Arena& arena_, EffectResources& resources_,
                      const char* name, PassStage stage, FGTexture target, ShaderId vertex,
                                        ShaderId fragment, std::initializer_list<PassTexture> textures,
                                        const void* uniforms, u32 uniformBytes, u32 vertexCount, bool depth,
                      bool blend, BlendMode blendMode, u32 samples) noexcept {
    const TextureDesc td = graph_.desc(target);
    PipelineKey key = PipelineKey::graphics(vertex, fragment, td.format, blend, blendMode);
    if (depth) {
        key.hasDepth = true;
        key.depthTest = true;
        key.depthWrite = true;
        key.depthCompare = CompareOp::GreaterOrEqual;   // Z reverso: limpa em 0
        key.depthFormat = SurfaceFormat::Depth32F;
    }
    key.sampleCount = static_cast<u8>(samples);
    auto pipe = shaders_.pipeline(key);
    if (!pipe.ok()) {
        resources_.effect_failure(pipe.status());
        return kInvalidIndex;
    }
    void* u = nullptr;
    if (uniforms && uniformBytes) {
        u = arena_.alloc(uniformBytes, 16);
        if (!u) {
            resources_.effect_failure(Status{Errc::OutOfMemory, "effect geometry uniform allocation failed"});
            return kInvalidIndex;
        }
        std::memcpy(u, uniforms, uniformBytes);
    }
    constexpr u32 kGeometryTextures = 4;
    struct Bind { FGTexture graph; u64 raw; u64 sampler; };
    struct Capture {
        PipelineHandle pipeline;
        Bind binds[kGeometryTextures];
        u32 count;
        const void* uniforms;
        u32 uniformBytes;
        u32 vertices;
    } cap{};
    cap.pipeline = *pipe;
    cap.uniforms = u;
    cap.uniformBytes = uniformBytes;
    cap.vertices = vertexCount;
    for (const PassTexture& t : textures) {
        if (cap.count >= kGeometryTextures) break;
        cap.binds[cap.count++] = Bind{t.graph, t.raw.id, shaders_.sampler(t.sampler).id};
    }
    auto record = [cap](PassContext& pc) {
        pc.cmds.bind_pipeline(cap.pipeline);
        for (u32 i = 0; i < cap.count; ++i) {
            const Bind& b = cap.binds[i];
            const TextureHandle tex = b.graph.valid() ? pc.texture(b.graph) : TextureHandle{b.raw};
            if (tex.valid()) pc.cmds.bind_texture(i, tex, SamplerHandle{b.sampler});
        }
        if (cap.uniforms) pc.cmds.set_uniforms(cap.uniforms, cap.uniformBytes);
        if (cap.vertices) pc.cmds.draw(cap.vertices);
    };
    u32 pass = kInvalidIndex;
    if (depth) {
        TextureDesc dd;
        dd.width = td.width;
        dd.height = td.height;
        dd.format = SurfaceFormat::Depth32F;
        dd.sampled = false;
        dd.renderTarget = true;
        dd.transient = true;
        dd.sampleCount = samples;
        const FGTexture z = graph_.create_texture("geometria-prof", dd);
        FGTexture color = target;
        if (samples > 1) {
            TextureDesc cd = dd;
            cd.format = td.format;
            color = graph_.create_texture("geometria-msaa", cd);
        }
        pass = graph_.add_raster_pass_depth(name, stage, color, LoadOp::Clear, Vec4{0, 0, 0, 0}, z, LoadOp::Clear,
                                            false, 0.0f, record);
        if (samples > 1) graph_.set_resolve(pass, target);
    } else {
        pass = graph_.add_raster_pass(name, stage, target, LoadOp::Clear, Vec4{0, 0, 0, 0}, record);
    }
    for (const PassTexture& t : textures) {
        if (t.graph.valid()) graph_.read(pass, t.graph);
    }
    return pass;
}
} // namespace

u32 EffectBuildContext::geometry_pass(const char* name, PassStage stage, FGTexture target, ShaderId vertex,
                                        ShaderId fragment, std::initializer_list<PassTexture> textures,
                                        const void* uniforms, u32 uniformBytes, u32 vertexCount, bool depth,
                                        bool blend, BlendMode blendMode) noexcept {
    return add_geometry_pass(graph_, shaders_, arena_, resources_, name, stage, target, vertex, fragment, textures,
                             uniforms, uniformBytes, vertexCount, depth, blend, blendMode, 1);
}

u32 EffectBuildContext::geometry_pass_smooth(const char* name, PassStage stage, FGTexture target, ShaderId vertex,
                                             ShaderId fragment, std::initializer_list<PassTexture> textures,
                                             const void* uniforms, u32 uniformBytes, u32 vertexCount,
                                             u32 samples) noexcept {
    return add_geometry_pass(graph_, shaders_, arena_, resources_, name, stage, target, vertex, fragment, textures,
                             uniforms, uniformBytes, vertexCount, true, false, BlendMode::Normal,
                             shaders_.msaa_samples(samples));
}

// =============================================================================
// EffectPlan
// =============================================================================
void EffectPlan::clear() noexcept {
    evals.clear();
    values.clear();
    colorOps.clear();
    stages.clear();
    blockers.clear();
    hasFold = false;
    foldMatrix = Mat4::identity();
    foldOpacity = 1.0f;
    foldEffectIndex = kInvalidIndex;
    droppedIdentity = 0;
    droppedUnknown = 0;
    fusedEffects = 0;
}

// =============================================================================
// Planejamento
// =============================================================================
void EffectGraph::plan(const Layer& layer, const EffectRegistry& registry, FrameIndex localTime,
                       f32 texelScale, const LayerPlacement& placement,
                       EffectResources* resources, EffectPlan& out, f64 framesPerSecond, const Composition* composition,
                       u32 firstEffect, u32 endEffect, bool skipHeavy) {
    plan_f(layer, registry, static_cast<f64>(localTime.value), texelScale, placement, resources, out, framesPerSecond,
           composition, firstEffect, endEffect, skipHeavy);
}

bool EffectGraph::is_heavy(const Effect& effect) noexcept {
    const EffectClass cls = effect.effect_class();
    if (cls == EffectClass::Domain || cls == EffectClass::PerPixel) return false;
    return cls == EffectClass::Temporal || cls == EffectClass::Global || effect.wants_history() || effect.wants_neighbors();
}

void EffectGraph::plan_f(const Layer& layer, const EffectRegistry& registry, f64 localTime,
                         f32 texelScale, const LayerPlacement& placement,
                         EffectResources* resources, EffectPlan& out, f64 framesPerSecond, const Composition* composition,
                         u32 firstEffect, u32 endEffect, bool skipHeavy) {
    out.clear();
    out.placement = placement;

    // `index`: a posição do efeito na camada (o que o painel, `blockers` e
    // `foldEffectIndex` usam). Os passos de um plugin de pilha herdam a do
    // plugin; os Motion Tile de um nulo pai vêm depois de todos os da camada.
    struct Source { const Layer* owner; const EffectInstance* effect; f64 time; u32 index; };
    // Memória de trabalho do planejamento, reaproveitada entre quadros (o
    // caminho quente não aloca: Perf8C.SteadyPlaybackOf50Layers...).
    static thread_local std::vector<Source> sources;
    static thread_local std::vector<Mat4> downstream;
    static thread_local std::vector<u8> hasDownstream;
    static thread_local std::vector<ParamValue> scratch;
    // Plugins de pilha: as instâncias dos embutidos que o plugin vira neste
    // instante (endereços estáveis: deque) e a posição de cada eval em `sources`.
    static thread_local std::deque<EffectInstance> expanded;
    static thread_local std::vector<StackStep> steps;
    static thread_local std::vector<ParamValue> stackValues;
    static thread_local std::vector<u32> evalSource;
    sources.clear();
    expanded.clear();
    evalSource.clear();
    // Copiar fundo: só a faixa pedida da pilha (o índice continua o da camada).
    const u32 effectEnd = std::min(endEffect, static_cast<u32>(layer.effects.size()));
    // Omega aparência (P0-4): decorações de Borda e sombra (role ≠ 0) desenham
    // DEPOIS dos efeitos comuns, na ordem traço → bordas → sombra, mesmo que a
    // pilha venha fora de ordem (colar/preset acrescentam no fim). O índice
    // continua a posição na camada.
    for (u8 rolePass = kEffectRoleNone; rolePass <= kLastEffectRole; ++rolePass)
    for (u32 k = firstEffect; k < effectEnd; ++k) {
        const EffectInstance& effect = layer.effects[k];
        if (effect.role != rolePass) continue;
        const Effect* fx = effect.enabled ? registry.find(effect.type) : nullptr;
        const ParameterRegistry* fxParams = fx && fx->expands_stack() ? registry.params(effect.type) : nullptr;
        if (fxParams) {
            stackValues.clear();
            for (u32 p = 0; p < fxParams->count(); ++p)
                stackValues.push_back(evaluate_param_f(layer.tracks, effect, p, fxParams->at(p), localTime));
            steps.clear();
            if (fx->expand_stack(stackValues.data(), fxParams->count(), steps)) {
                for (const StackStep& step : steps) {
                    const ParameterRegistry* sub = registry.params(step.type);
                    if (!sub || !registry.find(step.type)) continue;
                    EffectInstance& inst = expanded.emplace_back();
                    // Id fora do alcance das trilhas da camada: o passo usa só
                    // as constantes que o plugin calculou.
                    inst.id = 0xFFFE0000u + static_cast<u32>(expanded.size());
                    inst.type = step.type;
                    inst.enabled = true;
                    initialize_instance(inst, *sub);
                    for (const auto& [index, value] : step.values)
                        if (index < inst.params.size()) inst.params[index].constant = value;
                    sources.push_back({&layer, &inst, localTime, k});
                }
                continue;
            }
        }
        sources.push_back({&layer, &effect, localTime, k});
    }
    const f64 globalTime = localTime + layer.start.value - layer.offset.value;
    const FrameIndex global{static_cast<i64>(std::floor(globalTime))};
    // A null has no pixels. Its Motion Tile controls the raster of each child;
    // sample the null's animation clock, not the child's trimmed/remapped clock.
    const Layer* parent = composition && firstEffect == 0 ? composition->layer(layer.parent) : nullptr;
    u32 parentSources = 0;
    for (u32 depth = 0; parent && parent != &layer && depth < 16; ++depth) {
        if (parent->kind == LayerKind::Null && !parent->adjustment && parent->contains_time(global))
            for (const auto& effect : parent->effects)
                if (effect.type == effect_type_id(effect_keys::kMotionTile))
                    sources.push_back({parent, &effect, globalTime - parent->start.value + parent->offset.value,
                                       static_cast<u32>(layer.effects.size()) + parentSources++});
        parent = composition->layer(parent->parent);
    }
    // 0. A geometria afim DEPOIS de cada efeito (de trás para a frente): o
    //    produto dos Transform/Oscilar/Agitar seguintes, dobráveis ou não. Um
    //    efeito que mede o quadro visível (Motion Tile, os recortes pela área
    //    visível) precisa da matriz que leva a saída DELE ao quadro:
    //    camada · geometria seguinte. Só avalia os efeitos que dobram.
    downstream.assign(sources.size(), Mat4::identity());
    hasDownstream.assign(sources.size(), 0);
    {
        Mat4 acc = Mat4::identity();
        bool any = false;
        for (usize i = sources.size(); i-- > 0;) {
            downstream[i] = acc;
            hasDownstream[i] = any ? 1 : 0;
            const auto& source = sources[i];
            const EffectInstance& inst = *source.effect;
            if (!inst.enabled) continue;
            const Effect* effect = registry.find(inst.type);
            const ParameterRegistry* params = registry.params(inst.type);
            if (!effect || !params || effect->effect_class() != EffectClass::Domain) continue;
            scratch.clear();
            for (u32 p = 0; p < params->count(); ++p)
                scratch.push_back(placed_param(evaluate_param_f(source.owner->tracks, inst, p, params->at(p), source.time),
                                               params->at(p), placement));
            EffectEval e;
            e.effect = effect;
            e.instance = &inst;
            e.values = scratch.data();
            e.count = params->count();
            e.effectIndex = source.index;
            e.localTime = FrameIndex{static_cast<i64>(std::floor(source.time))};
            e.fractionalTime = source.time;
            e.compositionTime = globalTime;
            e.framesPerSecond = std::isfinite(framesPerSecond) && framesPerSecond > 0 ? framesPerSecond : 30.0;
            e.texelScale = texelScale;
            e.placement = &out.placement;
            e.layer = &layer;
            Mat4 m = Mat4::identity();
            f32 opacity = 1.0f;
            if (effect->fold_into_composite(e, m, opacity)) {
                // A pose que só existe depois dos recursos (a fase integrada do
                // Oscilar, o ponto do Move Along Path): sem ela a geometria
                // seguinte saía errada e a parede do Motion Tile abria buraco
                // quando o efeito andava.
                e.resources = resources;
                effect->resolve_resources(e);
                m = Mat4::identity();
                opacity = 1.0f;
                (void)effect->fold_into_composite(e, m, opacity);
                acc = acc * m;   // T_n · … · T_i: o mais tardio fica à esquerda
                any = true;
            }
        }
    }
    LayerPlacement stepPlacement = placement;
    // 1. Resolve os valores no instante e tira quem não contribui.
    for (u32 i = 0; i < sources.size(); ++i) {
        const auto& source = sources[i];
        const EffectInstance& inst = *source.effect;
        if (!inst.enabled) continue;

        const Effect* effect = registry.find(inst.type);
        const ParameterRegistry* params = registry.params(inst.type);
        // AE layers: Rascunho na prévia — o pesado sai do plano (como desligado).
        if (skipHeavy && effect && is_heavy(*effect)) continue;
        if (!effect || !params) {
            // Projeto de uma versão com um efeito que esta não tem: fica no
            // projeto, não desenha, e o painel mostra por quê.
            ++out.droppedUnknown;
            out.blockers.emplace_back(source.index, "efeito desconhecido nesta versao");
            continue;
        }

        const u32 offset = static_cast<u32>(out.values.size());
        for (u32 p = 0; p < params->count(); ++p) {
            out.values.push_back(placed_param(evaluate_param_f(source.owner->tracks, inst, p, params->at(p), source.time),
                                              params->at(p), placement));
        }

        EffectEval e;
        e.effect = effect;
        e.instance = &inst;
        e.resources = resources;
        e.values = out.values.data() + offset;
        e.valueOffset = offset;
        e.count = params->count();
        e.effectIndex = source.index;
        e.localTime = FrameIndex{static_cast<i64>(std::floor(source.time))};
        e.fractionalTime = source.time;
        e.compositionTime = globalTime;
        e.framesPerSecond = std::isfinite(framesPerSecond) && framesPerSecond > 0 ? framesPerSecond : 30.0;
        e.texelScale = texelScale;
        e.layer = &layer;
        e.parameterLayer = source.owner;
        e.clipProgress = static_cast<f32>(std::clamp(
            (globalTime - static_cast<f64>(layer.start.value)) /
            static_cast<f64>(std::max<i64>(1, layer.duration().value - 1)), 0.0, 1.0));
        // Identidade e recursos medem o quadro com a geometria SEGUINTE: um
        // Motion Tile a 100% numa camada que cobre o quadro deixa de ser
        // neutro quando um Transform depois dele a encolhe.
        stepPlacement.compFromLayer = hasDownstream[i] ? placement.compFromLayer * downstream[i] : placement.compFromLayer;
        e.placement = &stepPlacement;

        if (effect->is_identity(e)) {
            Mat4 identityFold = Mat4::identity();
            f32 identityOpacity = 1.f;
            if (effect->fold_into_composite(e, identityFold, identityOpacity)) out.foldEffectIndex = source.index;
            ++out.droppedIdentity;
            out.values.resize(offset);
            continue;
        }

        ColorOp op;
        if (effect->effect_class() == EffectClass::PerPixel && !effect->color_op(e, op)) {
            // Efeito por pixel que não produziu operação: é identidade na
            // prática (ex.: curvas sem LUT disponível no teste sem GPU).
            ++out.droppedIdentity;
            out.values.resize(offset);
            continue;
        }
        // O que só existe sob o lock (espectro do som) entra no eval agora.
        effect->resolve_resources(e);
        out.foldEffectIndex = kInvalidIndex;
        e.placement = &out.placement;
        out.evals.push_back(e);
        out.colorOps.push_back(op);
        evalSource.push_back(i);
    }

    // Os ponteiros para `values` só ficam estáveis depois que o vetor parou
    // de crescer.
    for (EffectEval& e : out.evals) e.values = out.values.data() + e.valueOffset;

    // 2. Transform no fim da pilha não precisa de passe: entra na matriz da
    //    composição. É a regra "transform não cria textura desnecessária".
    if (!out.evals.empty()) {
        const EffectEval& last = out.evals.back();
        Mat4 m = Mat4::identity();
        f32 opacity = 1.0f;
        if (last.effect->fold_into_composite(last, m, opacity)) {
            out.hasFold = true;
            out.foldMatrix = m;
            out.foldOpacity = opacity;
            out.foldEffectIndex = last.effectIndex;
            out.evals.pop_back();
            out.colorOps.pop_back();
            evalSource.pop_back();
        }
    }

    // 3. Agrupa: por pixel consecutivos viram UM passe (até o limite do
    //    shader, e com no máximo uma curva — o passe tem um slot de LUT).
    usize i = 0;
    while (i < out.evals.size()) {
        const EffectEval& first = out.evals[i];
        if (first.effect->effect_class() == EffectClass::PerPixel) {
            EffectStage st;
            st.kind = EffectStage::Kind::FusedColor;
            st.begin = static_cast<u32>(i);
            bool curveUsed = false;
            while (i < out.evals.size()
                   && out.evals[i].effect->effect_class() == EffectClass::PerPixel) {
                const bool isCurve = out.colorOps[i].code == ColorOpCode::Curves;
                if (st.count == kMaxFusedColorOps) {
                    out.blockers.emplace_back(out.evals[i].effectIndex,
                                              "passe de cor cheio (12 operacoes): novo passe");
                    break;
                }
                if (isCurve && curveUsed) {
                    out.blockers.emplace_back(out.evals[i].effectIndex,
                                              "segunda curva: um LUT por passe, novo passe");
                    break;
                }
                curveUsed = curveUsed || isCurve;
                ++st.count;
                ++i;
            }
            out.fusedEffects += st.count;
            out.stages.push_back(st);
            continue;
        }
        EffectStage st;
        st.kind = EffectStage::Kind::Single;
        st.begin = static_cast<u32>(i);
        st.count = 1;
        out.stages.push_back(st);
        if (first.effect->effect_class() == EffectClass::Domain && i + 1 < out.evals.size()) {
            out.blockers.emplace_back(first.effectIndex,
                                      "efeito de dominio: muda a geometria, quebra a fusao");
        }
        ++i;
    }

    // 3b. A geometria seguinte de cada etapa (ver EffectStage::after). Por
    //     pixel não mede o quadro: só as etapas de um efeito levam a matriz.
    for (EffectStage& st : out.stages) {
        if (st.kind != EffectStage::Kind::Single) continue;
        const u32 src = evalSource[st.begin];   // posição em `sources` (não na camada)
        if (src < downstream.size() && hasDownstream[src]) {
            st.after = downstream[src];
            st.hasAfter = true;
        }
    }

    // 4. Margens: quanto de vizinhança as etapas SEGUINTES leem. Uma etapa
    //    que recorta a própria saída ao quadro visível precisa deixar isto.
    f32 margin = 0.0f;
    bool fullExtent = false;
    // A parede do Motion Tile só existe até onde pedem. Um warp lê longe do pixel que
    // desenha e a maioria não sabe dizer quanto: pedia 0 e o que ficava além da região
    // saía preto. Depois de um Motion Tile todo warp pede pelo menos este alcance.
    usize tileStage = out.stages.size();
    for (usize s = 0; s < out.stages.size() && tileStage == out.stages.size(); ++s)
        for (u32 k = 0; k < out.stages[s].count; ++k)
            if (std::strcmp(out.evals[out.stages[s].begin + k].effect->info().key, effect_keys::kMotionTile) == 0) { tileStage = s; break; }
    const auto wall_reach = [](const EffectEval& e) noexcept -> f32 {
        const EffectInfo& info = e.effect->info();
        if (!e.placement || info.cls != EffectClass::Domain || std::strcmp(info.category, "Distorcer") != 0) return 0.0f;
        Mat4 transform = Mat4::identity();
        f32 opacity = 1.0f;
        if (e.effect->fold_into_composite(e, transform, opacity)) return 0.0f;
        return 0.6f * static_cast<f32>(std::max(e.placement->layerWidth, e.placement->layerHeight));
    };
    for (usize s = out.stages.size(); s-- > 0;) {
        EffectStage& st = out.stages[s];
        st.margin = margin;
        st.preserveFullExtent = fullExtent;
        for (u32 k = 0; k < st.count; ++k) {
            const EffectEval& e = out.evals[st.begin + k];
            // Tiling and surface deformation can bring offscreen pixels back
            // into view; clipping a previous stage would discard their input.
            if (e.effect->needs_full_input()) fullExtent = true;
            // A reader's radius is in this stage's OUTPUT coordinates.
            // Propagate it through the inverse affine before asking earlier
            // stages for pixels. Tile -> scale 10% -> blur 24px needs 240px
            // of tile padding, not 24px. Absolute inverse row sums bound
            // both axes, including rotation, reflection and uneven scale.
            if (margin > 0.0f && e.effect->effect_class() == EffectClass::Domain) {
                Mat4 m = Mat4::identity();
                f32 opacity = 1.0f;
                if (e.effect->fold_into_composite(e, m, opacity)) {
                    const f32 a = m.col[0].x, b = m.col[0].y;
                    const f32 c = m.col[1].x, d = m.col[1].y;
                    const f32 det = a * d - b * c;
                    if (std::isfinite(det) && std::fabs(det) >= 1e-9f) {
                        const f32 reach = std::max(std::fabs(d) + std::fabs(c),
                                                   std::fabs(b) + std::fabs(a)) / std::fabs(det);
                        const f32 expanded = margin * reach;
                        if (std::isfinite(expanded)) margin = expanded;
                    }
                }
            }
            const f32 own = e.effect->input_margin(e);
            margin += s > tileStage ? std::max(own, wall_reach(e)) : own;
        }
    }

    // 5. O que só valia sob o lock deixa de ser acessível.
    for (EffectEval& e : out.evals) {
        e.instance = nullptr;
        e.resources = nullptr;
        e.layer = nullptr;
        e.parameterLayer = nullptr;
    }
}

// =============================================================================
// Montagem
// =============================================================================
namespace {

std::atomic<u64> g_bypassed{0};
/// Tipos que já logaram a falha (log uma vez por tipo; o contador segue).
std::atomic<u32> g_loggedTypes[32]{};

void note_bypass(EffectTypeId type, const char* name) noexcept {
    g_bypassed.fetch_add(1, std::memory_order_relaxed);
    for (auto& slot : g_loggedTypes) {
        u32 cur = slot.load(std::memory_order_relaxed);
        if (cur == type) return;
        if (cur == 0 && slot.compare_exchange_strong(cur, type, std::memory_order_relaxed)) {
            AUREA_LOG_WARN("efeito '%s' falhou ao montar: bypass (a camada segue sem ele)", name ? name : "?");
            return;
        }
        if (cur == type) return;
    }
}

struct ColorStackUniforms {
    f32 header[4];
    f32 ops[kMaxFusedColorOps * 16];
};
static_assert(sizeof(ColorStackUniforms) == 16 + kMaxFusedColorOps * 64,
              "layout std140 do color_stack.frag");
static_assert(sizeof(ColorStackUniforms) <= binding::kMaxUniformBytes);

} // namespace

Status EffectGraph::build(const EffectPlan& plan, EffectBuildContext& ctx,
                          const LayerImage& input, LayerImage& out) {
    LayerImage cur = input;
    cur.history = FGTexture{};

    // DETECTAR MOVIMENTO: a fonte num instante anterior (quando o renderer a
    // trouxe) passa pelas MESMAS etapas que vêm antes do efeito que a pede —
    // senão uma cor ou um desfoque antes dele virariam "movimento" em todo
    // pixel. Depois da última etapa que pede, a imagem do passado sai de cena.
    usize lastHistory = plan.stages.size();
    for (usize i = 0; i < plan.stages.size(); ++i) {
        const EffectStage& st = plan.stages[i];
        if (st.kind == EffectStage::Kind::Single && plan.evals[st.begin].effect->wants_history()) lastHistory = i;
    }
    LayerImage hist;
    const bool carryHistory = input.history.valid() && lastHistory < plan.stages.size();
    if (carryHistory) hist = LayerImage{input.history, input.region, input.width, input.height};
    cur.neighbors = TemporalNeighbors{};
    // COMPOR COM O ORIGINAL: a imagem que entra na cadeia fica à mão dos efeitos
    // (`effect_chain_source`) — só a referência à textura, sem cópia.
    ChainSourceScope chainSource(ctx);
    const LayerImage origin = cur;
    const LayerImage histOrigin = hist;

    // APRIMORAR: os vizinhos no tempo da fonte andam como o passado — pelas
    // MESMAS etapas anteriores ao efeito que os lê (senão uma cor antes dele
    // faria o vizinho não casar com o quadro), e saem depois da última.
    usize lastNeighbors = plan.stages.size();
    for (usize i = 0; i < plan.stages.size(); ++i) {
        const EffectStage& st = plan.stages[i];
        if (st.kind == EffectStage::Kind::Single && plan.evals[st.begin].effect->wants_neighbors()) lastNeighbors = i;
    }
    EffectBuildContext::NeighborImage nb[kMaxTemporalNeighbors];
    u32 nbLive = 0;
    if (lastNeighbors < plan.stages.size()) {
        const u32 n = std::min<u32>(input.neighbors.count, kMaxTemporalNeighbors);
        for (u32 k = 0; k < n; ++k) {
            if (!input.neighbors.texture[k].valid() || input.neighbors.offset[k] == 0) continue;
            nb[nbLive++] = EffectBuildContext::NeighborImage{
                LayerImage{input.neighbors.texture[k], input.region, input.width, input.height},
                static_cast<i32>(input.neighbors.offset[k])};
        }
    }
    LayerImage nbOrigin[kMaxTemporalNeighbors];
    for (u32 k = 0; k < nbLive; ++k) nbOrigin[k] = nb[k].image;

    // Uma etapa sobre `img`. false = bypass (a imagem segue a mesma).
    auto run = [&](const EffectStage& st, LayerImage& img, bool past, const LayerImage& source) -> bool {
        if (st.kind == EffectStage::Kind::FusedColor) {
            ColorStackUniforms u{};
            u.header[0] = static_cast<f32>(st.count);
            // Tamanho do texel e densidade: a chave de croma com pré-desfoque
            // lê um anel de vizinhos medido em px da camada.
            u.header[1] = img.width > 0 ? 1.0f / static_cast<f32>(img.width) : 0.0f;
            u.header[2] = img.height > 0 ? 1.0f / static_cast<f32>(img.height) : 0.0f;
            u.header[3] = img.texel_scale_x();
            TextureHandle lut{};
            for (u32 k = 0; k < st.count; ++k) {
                const ColorOp& op = plan.colorOps[st.begin + k];
                f32* dst = u.ops + k * 16;
                std::memcpy(dst, op.p, sizeof(op.p));
                dst[0] = static_cast<f32>(static_cast<u32>(op.code));
                if (op.code == ColorOpCode::Curves) lut = op.lut;
            }
            LayerImage next = img;
            next.texture = ctx.texture("cor-fundida", img.width, img.height);
            // O bloco vai inteiro: o intervalo amarrado cobre o bloco declarado
            // no shader, e o laço lê só as `count` operações válidas.
            const u32 pass = ctx.fullscreen_pass(
                "cor-fundida", PassStage::Effects, next.texture, ShaderId::effects_color_stack_frag,
                {PassTexture{img.texture, {}, CommonSampler::NearestClamp},
                 PassTexture{{}, lut, CommonSampler::LinearClamp}},
                &u, sizeof(u));
            if (pass == kInvalidIndex) {
                // Sem pipeline o passe não existe: a layer segue sem os efeitos
                // de cor em vez de desenhar com estado inválido.
                ctx.resources().effect_failure(Status{Errc::PipelineCompileFailed,"fused color effect pipeline pending"});
                note_bypass(1u, "cor fundida");
                return false;
            }
            img = next;
            return true;
        }

        EffectEval e = plan.evals[st.begin];
        // O passado não se compara com o passado dele: o efeito que pede a
        // história só age na imagem do instante.
        if (past && e.effect->wants_history()) return false;
        e.values = plan.values.data() + e.valueOffset;
        e.placement = &plan.placement;
        LayerPlacement seen;
        if (st.hasAfter || st.preserveFullExtent) {
            // A imagem desta etapa chega ao quadro pela camada E pela
            // geometria dos efeitos seguintes (dobrados ou não).
            seen = plan.placement;
            if (st.hasAfter) seen.compFromLayer = plan.placement.compFromLayer * st.after;
            seen.preserveFullExtent = st.preserveFullExtent;
            e.placement = &seen;
        }
        const bool wants = !past && e.effect->wants_history();
        if (wants) ctx.set_history(carryHistory ? hist : LayerImage{});
        // Os vizinhos só vão para a imagem do instante; no passado e nos
        // próprios vizinhos o efeito monta só o espacial.
        const bool wantsNeighbors = !past && nbLive > 0 && e.effect->wants_neighbors();
        EffectBuildContext::NeighborImage selected[kMaxTemporalNeighbors];
        if (wantsNeighbors) {
            i32 offsets[kMaxTemporalNeighbors]{};
            const u32 wanted = std::min(e.effect->temporal_neighbors(e, offsets), kMaxTemporalNeighbors);
            u32 count = 0;
            for (u32 k = 0; k < wanted; ++k) {
                const auto found = std::find_if(nb, nb + nbLive, [&](const auto& sample) {
                    return sample.offset == offsets[k];
                });
                if (found != nb + nbLive) selected[count++] = *found;
            }
            ctx.set_neighbors(std::span<const EffectBuildContext::NeighborImage>(selected, count));
        }
        LayerImage next;
        ChainSourceScope::set(source);
        const Status s = e.effect->build(ctx, e, img, st.margin, next);
        if (wants) ctx.set_history(LayerImage{});
        if (wantsNeighbors) ctx.set_neighbors({});
        if (!s.ok() || !next.valid()) {
            ctx.resources().effect_failure(s.ok()
                ? Status{Errc::InvalidState,"effect produced an invalid output image"} : s);
            // Bypass: `img` segue sendo a entrada; o quadro não cai por um efeito.
            note_bypass(e.effect->type_id(), e.effect->info().name);
            return false;
        }
        next.history = FGTexture{};
        next.neighbors = TemporalNeighbors{};
        // A parede do Motion Tile segue parede enquanto a imagem passar da
        // caixa da camada (um efeito que recorta à caixa a encerra).
        if (img.tiled && !next.tiled) {
            const f32 lw = static_cast<f32>(plan.placement.layerWidth), lh = static_cast<f32>(plan.placement.layerHeight);
            next.tiled = lw > 0.0f && lh > 0.0f && (next.region.x < -0.5f || next.region.y < -0.5f
                || next.region.x + next.region.w > lw + 0.5f || next.region.y + next.region.h > lh + 0.5f);
        }
        img = next;
        return true;
    };

    for (usize i = 0; i < plan.stages.size(); ++i) {
        const EffectStage& st = plan.stages[i];
        (void)run(st, cur, false, origin);
        // A imagem do passado anda junto até a última etapa que a lê.
        if (carryHistory && i < lastHistory) (void)run(st, hist, true, histOrigin);
        // Os vizinhos idem, até a última etapa que os lê.
        if (i < lastNeighbors)
            for (u32 k = 0; k < nbLive; ++k) (void)run(st, nb[k].image, true, nbOrigin[k]);
    }

    out = cur;
    return OkStatus;
}

u64 EffectGraph::bypassed_total() noexcept { return g_bypassed.load(std::memory_order_relaxed); }

// =============================================================================
// Registro
// =============================================================================
EffectRegistry::EffectRegistry() : slots_(std::make_unique<std::atomic<Entry*>[]>(kCapacity)) {
    for (u32 i = 0; i < kCapacity; ++i) slots_[i].store(nullptr, std::memory_order_relaxed);
}

EffectRegistry::~EffectRegistry() = default;

Status EffectRegistry::add(std::unique_ptr<Effect> effect) {
    if (!effect) return Errc::InvalidArgument;
    const EffectTypeId id = effect->type_id();
    std::lock_guard<std::mutex> lock(writeMutex_);
    if (live(id)) {
        AUREA_LOG_ERROR("efeito com chave repetida: %s", effect->info().key);
        return Errc::AlreadyExists;
    }
    const u32 n = count_.load(std::memory_order_relaxed);
    // 1.1.5: a posição aposentada da MESMA chave (plugin reinstalado ou pasta
    // recarregada) volta a valer. Antes cada recarga gastava posições novas e o
    // registro enchia: os plugins saíam do catálogo depois de um tempo.
    u32 reuse = n;
    for (u32 i = 0; i < n; ++i) {
        const Entry* e = slots_[i].load(std::memory_order_relaxed);
        if (e->id == id && e->retired.load(std::memory_order_relaxed)) { reuse = i; break; }
    }
    if (reuse == n && n >= kCapacity) {
        AUREA_LOG_ERROR("registro de efeitos cheio: %s", effect->info().key);
        return Errc::BudgetExceeded;
    }
    auto entry = std::make_unique<Entry>();
    entry->id = id;
    effect->declare_parameters(entry->params);
    entry->effect = std::move(effect);
    Entry* raw = entry.get();
    owned_.push_back(std::move(entry));   // a entrada antiga da posição continua viva aqui
    // Publica: quem ler a posição (ou `count`) com acquire vê a entrada inteira.
    slots_[reuse].store(raw, std::memory_order_release);
    if (reuse == n) count_.store(n + 1, std::memory_order_release);
    return OkStatus;
}

bool EffectRegistry::retire(EffectTypeId id) noexcept {
    std::lock_guard<std::mutex> lock(writeMutex_);
    const Entry* e = live(id);
    if (!e) return false;
    const_cast<Entry*>(e)->retired.store(true, std::memory_order_release);
    return true;
}

bool EffectRegistry::has_room_for(EffectTypeId id) const noexcept {
    std::lock_guard<std::mutex> lock(writeMutex_);
    const u32 n = count_.load(std::memory_order_relaxed);
    bool retiredSlot = false;
    for (u32 i = 0; i < n; ++i) {
        const Entry* e = slots_[i].load(std::memory_order_relaxed);
        if (e->id != id) continue;
        if (!e->retired.load(std::memory_order_relaxed)) return false;
        retiredSlot = true;
    }
    return retiredSlot || n < kCapacity;
}

const EffectRegistry::Entry* EffectRegistry::live(EffectTypeId id) const noexcept {
    const u32 n = count_.load(std::memory_order_acquire);
    for (u32 i = 0; i < n; ++i) {
        const Entry* e = slot(i);
        if (e->id == id && !e->retired.load(std::memory_order_acquire)) return e;
    }
    return nullptr;
}

const Effect* EffectRegistry::find(EffectTypeId id) const noexcept {
    const Entry* e = live(id);
    return e ? e->effect.get() : nullptr;
}

const ParameterRegistry* EffectRegistry::params(EffectTypeId id) const noexcept {
    const Entry* e = live(id);
    return e ? &e->params : nullptr;
}

EffectTypeId EffectRegistry::find_key(std::string_view key) const noexcept {
    const EffectTypeId id = effect_type_id(key);
    return find(id) ? id : 0;
}

void EffectRegistry::collect_pipelines(std::vector<PipelineKey>& out, SurfaceFormat work) const {
    out.push_back(PipelineKey::fullscreen(ShaderId::effects_color_stack_frag, work));
    const u32 n = count();
    for (u32 i = 0; i < n; ++i) {
        if (retired_at(i)) continue;
        slot(i)->effect->pipelines(out, work);
    }
}

} // namespace aurea
