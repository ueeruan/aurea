#include "aurea/plugins/PluginSimulation.hpp"
#include "aurea/core/Time.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace aurea::plugins {
namespace {

constexpr usize kCheckpointBudget = 24u << 20;
constexpr usize kCheckpointLimit = 96;
constexpr u64 kSubmitBudgetNs = 250'000'000;
constexpr u64 kBatchInvocations = 524'288;
constexpr BufferUsage kStateUsage = BufferUsage::Storage | BufferUsage::TransferSrc | BufferUsage::TransferDst;

u32 groups_for(const ComputeDecl& compute, const ComputePassDecl& pass) noexcept {
    return (compute.dispatchElements + pass.workgroupSize - 1) / pass.workgroupSize;
}

Vec4 sample(const SimulationParameter& param, f64 local) noexcept {
    Vec4 value = param.value;
    f32* components[] = {&value.x, &value.y, &value.z, &value.w};
    for (usize c = 0; c < 4; ++c) {
        if (!param.tracks[c]) continue;
        const f32 sampled = param.tracks[c]->sample_f(local);
        if (std::isfinite(sampled)) *components[c] = sampled;
    }
    if (param.kind == ParamKind::Angle) value.x *= 3.14159265358979323846f / 180.0f;
    if (param.kind == ParamKind::Color && param.srgb)
        value = Vec4{Color::linear_to_srgb(value.x), Color::linear_to_srgb(value.y), Color::linear_to_srgb(value.z), value.w};
    return value;
}

} // namespace

bool simulation_supported(const GPUCapabilities& gpu, const ComputeDecl& compute) noexcept {
    if (gpu.maxComputeStorageBuffers < 2 || gpu.maxFragmentStorageBuffers < 1 ||
        !gpu.maxComputeWorkGroupCount[0] || static_cast<u64>(compute.storageElements) * 16 > gpu.maxStorageBufferRange)
        return false;
    for (const auto& pass : compute.passes) {
        if (!pass.workgroupSize || pass.workgroupSize > gpu.maxComputeWorkGroupSize[0] ||
            pass.workgroupSize > gpu.maxComputeWorkGroupInvocations ||
            groups_for(compute, pass) > gpu.maxComputeWorkGroupCount[0])
            return false;
    }
    return compute.enabled();
}

u64 simulation_key(const SimulationRequest& request) noexcept {
    u64 hash = 14695981039346656037ull;
    const auto mix = [&](u64 item) { hash = (hash ^ item) * 1099511628211ull; };
    const auto real = [&](f32 item) { mix(std::bit_cast<u32>(item)); };
    for (const ShaderId shader : request.program->shaders) mix(static_cast<u32>(shader));
    mix(std::bit_cast<u64>(request.framesPerSecond));
    mix(std::bit_cast<u64>(request.localStart));
    for (const auto& param : request.parameters) {
        for (const f32 component : {param.value.x, param.value.y, param.value.z, param.value.w}) real(component);
        for (const auto& track : param.tracks) {
            mix(track ? track->keys.size() + 1u : 0u);
            if (!track) continue;
            for (const auto& key : track->keys) {
                mix(static_cast<u64>(key.time.value));
                mix(static_cast<u32>(key.interp));
                for (const f32 value : {key.value, key.bx1, key.by1, key.bx2, key.by2, key.tangentIn, key.tangentOut})
                    real(value);
                mix(key.easingPreset);
                mix(key.easePower);
                mix(key.flags);
            }
        }
    }
    return hash;
}

SimulationCache::~SimulationCache() { clear(); }

void SimulationCache::forget() noexcept {
    checkpoints_.clear();
    timedOutPrograms_.clear();
    work_[0] = work_[1] = zero_ = {};
    workspaceBytes_ = checkpointBytes_ = 0;
}

void SimulationCache::clear() noexcept {
    for (const auto& item : checkpoints_) gpu_.destroy_buffer(item.buffer);
    for (const auto buffer : {work_[0], work_[1], zero_})
        if (buffer.valid()) gpu_.destroy_buffer(buffer);
    forget();
}

void SimulationCache::begin_batch() noexcept { ++batch_; }

bool SimulationCache::reserve(usize bytes, BufferHandle keep) noexcept {
    while (checkpointBytes_ + bytes > kCheckpointBudget || checkpoints_.size() >= kCheckpointLimit) {
        auto victim = checkpoints_.end();
        for (auto it = checkpoints_.begin(); it != checkpoints_.end(); ++it) {
            if (it->buffer == keep || it->touched == batch_) continue;
            if (victim == checkpoints_.end() || (it->periodic != victim->periodic ? !it->periodic : it->touched < victim->touched))
                victim = it;
        }
        if (victim == checkpoints_.end()) return false;
        gpu_.destroy_buffer(victim->buffer);
        checkpointBytes_ -= victim->bytes;
        checkpoints_.erase(victim);
    }
    return true;
}

Status SimulationCache::workspace(usize bytes) noexcept {
    if (bytes <= workspaceBytes_) return OkStatus;
    for (auto& buffer : work_) {
        if (buffer.valid()) gpu_.destroy_buffer(buffer);
        buffer = {};
    }
    if (zero_.valid()) gpu_.destroy_buffer(zero_);
    zero_ = {};
    workspaceBytes_ = 0;
    for (auto& buffer : work_) {
        auto made = gpu_.create_buffer({bytes, kStateUsage, MemoryAccess::GpuOnly, "plugin-sim-work"});
        if (!made.ok()) return made.status();
        buffer = *made;
    }
    auto made = gpu_.create_buffer({bytes, kStateUsage, MemoryAccess::Upload, "plugin-sim-zero"});
    if (!made.ok()) return made.status();
    zero_ = *made;
    std::vector<u8> zeros(bytes);
    if (const Status written = gpu_.write_buffer(zero_, 0, zeros.data(), bytes); !written.ok()) return written;
    workspaceBytes_ = bytes;
    return OkStatus;
}

Status SimulationCache::prepare(const SimulationRequest& request, ShaderLibrary& shaders,
                                u64 deadlineNs, const std::atomic_bool* cancel, BufferHandle& output) noexcept {
    output = {};
    if (!request.program) return OkStatus;
    const auto& program = *request.program;
    const auto& compute = program.declaration;
    if (!simulation_supported(gpu_.capabilities(), compute)) return OkStatus;
    if (compute.passes.size() != program.shaders.size() || !compute.stepsPerFrame || !compute.checkpointInterval)
        return Errc::InvalidState;
    const auto programId = static_cast<u32>(program.shaders.front());
    if (timedOutPrograms_.contains(programId))
        return Status{Errc::BudgetExceeded, "plugin compute exceeded its GPU time budget"};
    auto previous = checkpoints_.end();
    for (auto it = checkpoints_.begin(); it != checkpoints_.end(); ++it) {
        if (it->key == request.key && it->step <= request.step &&
            (previous == checkpoints_.end() || it->step > previous->step)) previous = it;
    }
    if (previous != checkpoints_.end() && previous->step == request.step) {
        previous->touched = batch_;
        output = previous->buffer;
        return OkStatus;
    }
    if (monotonic_ns() >= deadlineNs) return Errc::Busy;
    const usize bytes = static_cast<usize>(compute.storageElements) * 16;
    if (const Status valid = workspace(bytes); !valid.ok()) return valid;

    std::vector<PipelineHandle> pipes;
    u64 workPerStep = 0;
    for (usize pass = 0; pass < program.shaders.size(); ++pass) {
        auto result = shaders.pipeline(PipelineKey::compute_shader(program.shaders[pass]));
        if (!result.ok()) return result.status();
        pipes.push_back(*result);
        const auto& spec = compute.passes[pass];
        workPerStep += static_cast<u64>(groups_for(compute, spec)) * spec.workgroupSize;
    }
    if (pipes.empty() || !workPerStep) return Errc::InvalidState;

    const f64 fps = request.framesPerSecond;
    const u32 steps = compute.stepsPerFrame;
    const f32 dt = compute.fixedTimestep > 0 ? compute.fixedTimestep : static_cast<f32>(1.0 / (fps * steps));
    const i64 interval = static_cast<i64>(compute.checkpointInterval) * steps;
    const i64 maxBatch = static_cast<i64>(std::clamp<u64>(kBatchInvocations / workPerStep, 1, 16));
    i64 completed = previous != checkpoints_.end() ? previous->step : -1;
    BufferHandle front = previous != checkpoints_.end() ? previous->buffer : zero_;
    std::vector<Vec4> uniforms(1 + std::max<usize>(1, request.parameters.size()));
    while (completed < request.step) {
        if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
        if (monotonic_ns() >= deadlineNs) return Errc::Busy;
        if (!reserve(bytes, front)) return Status{Errc::BudgetExceeded, "plugin simulation checkpoint budget"};
        const auto saved = gpu_.create_buffer({bytes, kStateUsage, MemoryAccess::GpuOnly, "plugin-sim-checkpoint"});
        if (!saved.ok()) return saved.status();
        const i64 checkpoint = (completed / interval + 1) * interval;
        const i64 finish = std::min({request.step, completed + maxBatch, completed < 0 ? i64{0} : checkpoint});
        FrameBegin frame;
        Status status = gpu_.begin_offscreen_frame(frame);
        if (status.ok()) {
            auto& cmd = *frame.commands;
            cmd.storage_barrier();
            u32 back = 0;
            for (i64 step = completed + 1; step <= finish; ++step) {
                const f64 local = request.localStart + static_cast<f64>(step) / steps;
                bool reset = step == 0;
                for (usize p = 0; p < request.parameters.size(); ++p) {
                    const auto& param = request.parameters[p];
                    uniforms[p + 1] = sample(param, local);
                    if (compute.resetOnParameterChange && !reset)
                        reset = std::bit_cast<std::array<u32, 4>>(uniforms[p + 1]) !=
                                std::bit_cast<std::array<u32, 4>>(sample(param, local - 1.0 / steps));
                }
                if (reset) front = zero_;
                uniforms[0] = Vec4{static_cast<f32>(step * static_cast<f64>(dt)), dt,
                                   static_cast<f32>(step), reset ? 1.0f : 0.0f};
                for (usize p = 0; p < pipes.size(); ++p) {
                    cmd.bind_pipeline(pipes[p]);
                    cmd.bind_storage_buffer_at(0, front);
                    cmd.bind_storage_buffer_at(1, work_[back]);
                    cmd.set_uniforms(uniforms.data(), static_cast<u32>(uniforms.size() * sizeof(Vec4)));
                    cmd.dispatch(groups_for(compute, compute.passes[p]), 1, 1);
                    cmd.storage_barrier();
                    front = work_[back];
                    back ^= 1u;
                }
            }
            status = cmd.copy_buffer(front, *saved, bytes);
            const Status submitted = gpu_.end_frame();
            if (status.ok()) status = submitted;
            if (status.ok()) status = gpu_.wait_frame(frame.frameNumber, kSubmitBudgetNs);
        }
        if (!status.ok()) {
            gpu_.destroy_buffer(*saved);
            if (status.code() == Errc::Timeout) {
                timedOutPrograms_.insert(programId);
                return Status{Errc::BudgetExceeded, "plugin compute exceeded its GPU time budget"};
            }
            return status;
        }
        // Unpinned, non-periodic intermediate checkpoints are only needed
        // until the next finished chunk of this simulation.
        for (auto it = checkpoints_.begin(); it != checkpoints_.end();) {
            if (it->key == request.key && !it->periodic && it->touched != batch_ && it->step < finish) {
                gpu_.destroy_buffer(it->buffer);
                checkpointBytes_ -= it->bytes;
                it = checkpoints_.erase(it);
            } else ++it;
        }
        checkpoints_.push_back({request.key, finish, *saved, bytes,
                               finish == request.step ? batch_ : batch_ - 1, finish % interval == 0});
        checkpointBytes_ += bytes;
        front = *saved;
        progress_ += static_cast<u64>(finish - completed);
        completed = finish;
    }
    output = front;
    return OkStatus;
}

} // namespace aurea::plugins
