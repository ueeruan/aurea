#pragma once

#include "aurea/animation/Curve.hpp"
#include "aurea/plugins/Plugin.hpp"
#include "aurea/render/ShaderLibrary.hpp"

#include <atomic>
#include <list>
#include <optional>
#include <unordered_set>

namespace aurea::plugins {

/// Immutable authoring input. The same inputs replay the same state in a
/// viewport, a thumbnail or an offline renderer.
struct SimulationParameter {
    Vec4 value{};
    std::array<std::optional<Track>, 4> tracks;
    ParamKind kind = ParamKind::Float;
    bool srgb = false;
};

struct SimulationProgram {
    ComputeDecl declaration;
    std::vector<ShaderId> shaders;
};

struct SimulationRequest {
    std::shared_ptr<const SimulationProgram> program;
    std::vector<SimulationParameter> parameters;
    u64 key = 0;
    i64 step = 0;
    f64 framesPerSecond = 30;
    f64 localStart = 0;
};

[[nodiscard]] bool simulation_supported(const GPUCapabilities& gpu, const ComputeDecl& compute) noexcept;
[[nodiscard]] u64 simulation_key(const SimulationRequest& request) noexcept;

class SimulationCache {
public:
    explicit SimulationCache(GPUBackend& backend) noexcept : gpu_(backend) {}
    ~SimulationCache();
    void clear() noexcept;
    void forget() noexcept;
    void begin_batch() noexcept;
    [[nodiscard]] u64 progress() const noexcept { return progress_; }
    [[nodiscard]] Status prepare(const SimulationRequest& request, ShaderLibrary& shaders,
                                 u64 deadlineNs, const std::atomic_bool* cancel, BufferHandle& output) noexcept;

private:
    struct Checkpoint {
        u64 key = 0;
        i64 step = -1;
        BufferHandle buffer{};
        usize bytes = 0;
        u64 touched = 0;
        bool periodic = false;
    };
    [[nodiscard]] bool reserve(usize bytes, BufferHandle keep) noexcept;
    [[nodiscard]] Status workspace(usize bytes) noexcept;

    GPUBackend& gpu_;
    std::list<Checkpoint> checkpoints_;
    std::unordered_set<u32> timedOutPrograms_;
    BufferHandle work_[2]{};
    BufferHandle zero_{};
    usize workspaceBytes_ = 0;
    usize checkpointBytes_ = 0;
    u64 batch_ = 0;
    u64 progress_ = 0;
};

} // namespace aurea::plugins
