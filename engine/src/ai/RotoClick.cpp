#include "aurea/ai/RotoClick.hpp"

#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "hyper/neural/NeuralCommon.hpp"
#include <gpu.h>

#include <datareader.h>
#include <net.h>

#include <algorithm>
#include <cmath>
#include <new>
#include <limits>

namespace aurea::ai {
namespace embedded {
const unsigned char* roto_click_encoder_weights();
const char* roto_click_encoder_param();
const unsigned char* roto_click_decoder_weights();
const char* roto_click_decoder_param();
const unsigned char* roto_click_prompt();
const unsigned char* roto_mem_encoder_weights();
const char* roto_mem_encoder_param();
const unsigned char* roto_mem_attention_weights();
const char* roto_mem_attention_param();
const unsigned char* roto_mem_tables();
}
namespace {
constexpr u32 kGrid = 32;       // saída do encoder: 256 × 32 × 32
constexpr u32 kChannels = 256;
constexpr u32 kLow = 128;       // máscaras do decoder
constexpr u32 kCandidates = 4;  // 0 = máscara única; 1..3 = uma por escala
// Dois candidatos quase empatados: o maior. Um toque costuma querer o objeto
// inteiro, e sem a margem o ruído numérico decide entre a parte e o todo.
constexpr f32 kTieMargin = 0.01f;

// Layout de efficienttam-ti-prompt.bin (f32): matriz gaussiana 2×128, tabela de
// rótulos 5×256 ([-1, 0, 1, 2, 3]), "sem máscara" 256 e "sem memória" 256.
constexpr usize kTableAt = 2 * 128;
constexpr usize kNoMaskAt = kTableAt + 5 * kChannels;
constexpr usize kNoMemoryAt = kNoMaskAt + kChannels;
constexpr u32 kLabelPadding = 0, kLabelBackground = 1, kLabelObject = 2;

const f32* prompt_table() noexcept { return reinterpret_cast<const f32*>(embedded::roto_click_prompt()); }

class Budget final : public ncnn::Allocator {
public:
    void* fastMalloc(size_t size) override {
        constexpr size_t budget = 192u * 1024u * 1024u;
        if (size > budget - 64 || live_ > budget - size - 64) {
            AUREA_LOG_WARN("RotoClick allocation budget: live=%zu request=%zu", live_, size);
            return nullptr;
        }
        auto* base = static_cast<unsigned char*>(ncnn::fastMalloc(size + 64));
        if (!base) return nullptr;
        *reinterpret_cast<size_t*>(base) = size + 64;
        live_ += size + 64;
        peak_ = std::max(peak_, live_);
        return base + 64;
    }
    void fastFree(void* ptr) override {
        if (!ptr) return;
        auto* base = static_cast<unsigned char*>(ptr) - 64;
        live_ -= *reinterpret_cast<size_t*>(base);
        ncnn::fastFree(base);
    }
    [[nodiscard]] size_t peak() const noexcept { return peak_; }
private:
    size_t live_ = 0, peak_ = 0;
};

bool load(ncnn::Net& net, const char* param, const unsigned char* weights, bool gpu) {
    if (!param || !weights) return false;
    net.opt.num_threads = 1;
    net.opt.use_vulkan_compute = false;
    net.opt.lightmode = true;
    net.opt.use_fp16_packed = false;
    net.opt.use_fp16_storage = false;
#if NCNN_VULKAN
    if (gpu && hyper::neural::vulkan_device_available()) {
        const int index = ncnn::get_default_gpu_index();
        net.set_vulkan_device(index);
        net.opt.use_vulkan_compute = true;
        net.opt.use_fp16_storage = ncnn::get_gpu_info(index).support_fp16_storage();
        net.opt.use_fp16_packed = ncnn::get_gpu_info(index).support_fp16_packed();
    }
#else
    (void)gpu;
#endif
    net.opt.use_fp16_arithmetic = false;
    net.opt.use_bf16_storage = false;
    net.opt.use_shader_local_memory = false;
    net.opt.use_winograd_convolution = false;
    net.opt.use_sgemm_convolution = false;
    ncnn::DataReaderFromMemory reader(weights);
    return net.load_param_mem(param) == 0 && net.load_model(reader) == 0;
}

/// Pontos da rede: cada clique e a marca final de "sem caixa".
void sparse_tokens(const RotoClick::Point* points, u32 count, ncnn::Mat& out) {
    const f32* c = prompt_table();
    const f32* table = c + kTableAt;
    for (u32 i = 0; i <= count; ++i) {
        const bool padding = i == count;
        const f32 half = 0.5f / RotoClick::kInput;
        const f32 x = padding ? half : std::clamp(points[i].x + half, 0.0f, 1.0f);
        const f32 y = padding ? half : std::clamp(points[i].y + half, 0.0f, 1.0f);
        const u32 label = padding ? kLabelPadding : points[i].positive ? kLabelObject : kLabelBackground;
        const f32* row = table + static_cast<usize>(label) * kChannels;
        f32* token = out.row(static_cast<int>(i));
        for (u32 k = 0; k < 128; ++k) {
            const f32 v = (x * 2.0f - 1.0f) * c[k] + (y * 2.0f - 1.0f) * c[128 + k];
            token[k] = (padding ? 0.0f : std::sin(v)) + row[k];
            token[128 + k] = (padding ? 0.0f : std::cos(v)) + row[128 + k];
        }
    }
}

/// Qual candidato vale. Com um clique só: a rede dá três escalas; fica a de nota
/// melhor que contém o clique. Com vários, a máscara única (como no SAM).
u32 pick_candidate(const ncnn::Mat& masks, const f32* scores, const RotoClick::Point* points, u32 count) {
    if (count > 1) return 0;
    const u32 px = std::min(kLow - 1, static_cast<u32>(std::clamp(points[0].x, 0.0f, 1.0f) * kLow));
    const u32 py = std::min(kLow - 1, static_cast<u32>(std::clamp(points[0].y, 0.0f, 1.0f) * kLow));
    auto holds = [&](u32 m) { return masks.channel(static_cast<int>(m)).row(static_cast<int>(py))[px] > 0.0f; };
    f32 best = -1e30f;
    for (u32 m = 1; m < kCandidates; ++m) if (holds(m)) best = std::max(best, scores[m]);
    const bool any = best > -1e29f;
    if (!any) for (u32 m = 1; m < kCandidates; ++m) best = std::max(best, scores[m]);
    u32 chosen = 1;
    usize largest = 0;
    for (u32 m = 1; m < kCandidates; ++m) {
        if (scores[m] < best - kTieMargin || (any && !holds(m))) continue;
        const f32* p = masks.channel(static_cast<int>(m));
        usize area = 0;
        for (u32 i = 0; i < kLow * kLow; ++i) area += p[i] > 0.0f;
        if (area >= largest) { largest = area; chosen = m; }
    }
    return chosen;
}

/// Logits 128² → probabilidade size² (bilinear, centros de pixel).
void upsample(const f32* logits, u32 size, std::vector<f32>& out) {
    out.resize(static_cast<usize>(size) * size);
    const f32 scale = static_cast<f32>(kLow) / static_cast<f32>(size);
    for (u32 y = 0; y < size; ++y) {
        const f32 fy = std::clamp((y + 0.5f) * scale - 0.5f, 0.0f, static_cast<f32>(kLow - 1));
        const u32 y0 = static_cast<u32>(fy), y1 = std::min(y0 + 1, kLow - 1);
        const f32 ty = fy - static_cast<f32>(y0);
        for (u32 x = 0; x < size; ++x) {
            const f32 fx = std::clamp((x + 0.5f) * scale - 0.5f, 0.0f, static_cast<f32>(kLow - 1));
            const u32 x0 = static_cast<u32>(fx), x1 = std::min(x0 + 1, kLow - 1);
            const f32 tx = fx - static_cast<f32>(x0);
            const f32 top = logits[y0 * kLow + x0] * (1.0f - tx) + logits[y0 * kLow + x1] * tx;
            const f32 low = logits[y1 * kLow + x0] * (1.0f - tx) + logits[y1 * kLow + x1] * tx;
            const f32 v = top * (1.0f - ty) + low * ty;
            out[static_cast<usize>(y) * size + x] = 1.0f / (1.0f + std::exp(-v));
        }
    }
}
} // namespace

bool RotoClick::encode(const u8* rgb, bool gpu) {
    ncnn::Net net;
    if (!load(net, embedded::roto_click_encoder_param(), embedded::roto_click_encoder_weights(), gpu)) {
        AUREA_LOG_WARN("RotoClick: encoder could not be loaded");
        return false;
    }
    Budget allocator;
    const f32 mean[3] = {0.485f, 0.456f, 0.406f};
    const f32 inv[3] = {1.0f / 0.229f, 1.0f / 0.224f, 1.0f / 0.225f};
    const auto start = monotonic_ns();
    ncnn::Mat input(static_cast<int>(kInput), static_cast<int>(kInput), 3, sizeof(f32), &allocator);
    if (input.empty()) return false;
    for (int c = 0; c < 3; ++c) {
        f32* plane = input.channel(c);
        for (u32 i = 0; i < kInput * kInput; ++i) plane[i] = (rgb[static_cast<usize>(i) * 3 + static_cast<usize>(c)] * (1.0f / 255.0f) - mean[c]) * inv[c];
    }
    ncnn::Extractor ex = net.create_extractor();
    ex.set_blob_allocator(&allocator);
    ex.set_workspace_allocator(&allocator);
    ncnn::Mat out;
    const int a = ex.input("in0", input);
    const int b = a ? a : ex.extract("out0", out);
    if (b || out.empty() || out.elempack != 1 || out.elemsize != sizeof(f32) || out.w != static_cast<int>(kGrid) || out.h != static_cast<int>(kGrid) || out.c != static_cast<int>(kChannels)) {
        AUREA_LOG_WARN("RotoClick encoder input=%d output=%d dims=%d,%d,%d", a, b, out.w, out.h, out.c);
        return false;
    }
    features_.resize(static_cast<usize>(kChannels) * kGrid * kGrid);
    for (u32 c = 0; c < kChannels; ++c) {
        const f32* plane = out.channel(static_cast<int>(c));
        std::copy(plane, plane + kGrid * kGrid, features_.begin() + static_cast<std::ptrdiff_t>(static_cast<usize>(c) * kGrid * kGrid));
    }
    AUREA_LOG_INFO("RotoClick encoder %.1f ms peak %.1f MiB", (monotonic_ns() - start) * 1e-6, allocator.peak() / 1048576.0);
    return true;
}

bool RotoClick::decode(const Point* points, u32 count, u32 size, std::vector<f32>& out, bool gpu, std::array<f32, 256>* objectPointer) {
    ncnn::Net net;
    if (!load(net, embedded::roto_click_decoder_param(), embedded::roto_click_decoder_weights(), gpu)) {
        AUREA_LOG_WARN("RotoClick: decoder could not be loaded");
        return false;
    }
    Budget allocator;
    const auto start = monotonic_ns();
    const f32* c = prompt_table();
    const int g = static_cast<int>(kGrid), n = static_cast<int>(kChannels);
    ncnn::Mat pixels(g, g, n, sizeof(f32), &allocator);
    ncnn::Mat dense(g, g, n, sizeof(f32), &allocator);
    ncnn::Mat sparse(n, static_cast<int>(count + 1), sizeof(f32), &allocator);
    if (pixels.empty() || dense.empty() || sparse.empty()) return false;
    for (u32 k = 0; k < kChannels; ++k) {
        f32* p = pixels.channel(static_cast<int>(k));
        f32* d = dense.channel(static_cast<int>(k));
        const f32* f = features_.data() + static_cast<usize>(k) * kGrid * kGrid;
        const f32 noMemory = c[kNoMemoryAt + k], noMask = c[kNoMaskAt + k];
        for (u32 i = 0; i < kGrid * kGrid; ++i) { p[i] = f[i] + (count ? noMemory : 0.0f); d[i] = noMask; }
    }
    sparse_tokens(points, count, sparse);
    ncnn::Extractor ex = net.create_extractor();
    ex.set_blob_allocator(&allocator);
    ex.set_workspace_allocator(&allocator);
    ncnn::Mat masks, scores, objectScore;
    int r = ex.input("in0", pixels);
    if (!r) r = ex.input("in1", dense);
    if (!r) r = ex.input("in2", sparse);
    if (!r) r = ex.extract("out0", masks);
    if (!r) r = ex.extract("out1", scores);
    if (!r) r = ex.extract("out3", objectScore);
    if (r || masks.elempack != 1 || masks.elemsize != sizeof(f32) || scores.elemsize != sizeof(f32) || objectScore.elemsize != sizeof(f32) || masks.w != static_cast<int>(kLow) || masks.h != static_cast<int>(kLow) || masks.c != static_cast<int>(kCandidates)
        || scores.total() < kCandidates || objectScore.empty()) {
        AUREA_LOG_WARN("RotoClick decoder status=%d masks=%d,%d,%d scores=%zu", r, masks.w, masks.h, masks.c, scores.total());
        return false;
    }
    const f32 object = static_cast<const f32*>(objectScore.data)[0];
    if (!(object > 0.0f)) {
        AUREA_LOG_INFO("RotoClick: no object at the click (score %.2f)", object);
        return false;
    }
    const f32* candidates = static_cast<const f32*>(scores.data);
    const u32 chosen = count ? pick_candidate(masks, candidates, points, count) : 0u;
    if (objectPointer) {
        ncnn::Mat embeddings;
        if (ex.extract("out2", embeddings) || embeddings.w != kChannels || embeddings.h != kCandidates
            || embeddings.elempack != 1 || embeddings.elemsize != sizeof(f32)) return false;
        std::copy_n(embeddings.row(chosen), objectPointer->size(), objectPointer->begin());
    }
    upsample(masks.channel(static_cast<int>(chosen)), size, out);
    AUREA_LOG_INFO("RotoClick decoder %.1f ms peak %.1f MiB mask %u score %.3f", (monotonic_ns() - start) * 1e-6,
                   allocator.peak() / 1048576.0, chosen, candidates[chosen]);
    return true;
}

bool RotoClick::run(u64 imageKey, const u8* rgb, const Point* points, u32 count, u32 size, std::vector<f32>& out, bool preferGpu) try {
    if (!rgb || !points || !count || !size || !embedded::roto_click_prompt()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (count > kMaxPoints) { points += count - kMaxPoints; count = kMaxPoints; }
    if (featuresKey_ != imageKey || features_.empty()) {
        featuresKey_ = 0;
        if (!encode(rgb, preferGpu) && (!preferGpu || !encode(rgb, false))) { features_.clear(); return false; }
        featuresKey_ = imageKey;
    }
    return decode(points, count, size, out, preferGpu) || (preferGpu && decode(points, count, size, out, false));
} catch (const std::bad_alloc&) {
    AUREA_LOG_WARN("RotoClick: out of memory");
    return false;
}

bool RotoClick::remember(u64 identity, i64 frame, u32 size, bool gpu, ReadMemoryFrame read, void* user) {
    for (auto& slice : memory_) {
        if (slice.identity == identity && slice.frame == frame && !slice.tokens.empty()) {
            slice.stamp = ++stamp_;
            return true;
        }
    }
    std::vector<u8> rgb;
    std::vector<f32> matte;
    if (!read(user, frame, rgb, matte) || rgb.size() != kInput * kInput * 3 || matte.size() != static_cast<usize>(size) * size)
        return false;
    if (!encode(rgb.data(), gpu)) return false;
    f64 sumX = 0.0, sumY = 0.0;
    usize area = 0;
    for (u32 y = 0; y < size; ++y) for (u32 x = 0; x < size; ++x) {
        if (matte[static_cast<usize>(y) * size + x] <= 0.5f) continue;
        sumX += x + 0.5; sumY += y + 0.5; ++area;
    }
    std::array<f32, 256> object{};
    bool hasObject = false;
    if (area) {
        const f64 x = sumX / area, y = sumY / area;
        f64 best = std::numeric_limits<f64>::max();
        Point point;
        for (u32 row = 0; row < size; ++row) for (u32 col = 0; col < size; ++col) {
            if (matte[static_cast<usize>(row) * size + col] <= 0.5f) continue;
            const f64 dx = col + 0.5 - x, dy = row + 0.5 - y;
            const f64 distance = dx * dx + dy * dy;
            if (distance < best) {
                best = distance;
                point = {(col + 0.5f) / size, (row + 0.5f) / size, true};
            }
        }
        std::vector<f32> unused;
        hasObject = decode(&point, 1, 1, unused, gpu, &object);
    }
    Budget allocator;
    const int side = static_cast<int>(kGrid);
    ncnn::Mat pixels(side, side, static_cast<int>(kChannels), sizeof(f32), &allocator);
    ncnn::Mat mask(static_cast<int>(kInput), static_cast<int>(kInput), 1, sizeof(f32), &allocator);
    if (pixels.empty() || mask.empty()) return false;
    for (u32 c = 0; c < kChannels; ++c)
        std::copy_n(features_.data() + c * kGrid * kGrid, kGrid * kGrid, static_cast<f32*>(pixels.channel(c)));
    for (u32 y = 0; y < kInput; ++y) {
        f32* row = mask.row(y);
        for (u32 x = 0; x < kInput; ++x)
            row[x] = 20.0f * matte[static_cast<usize>(y * size / kInput) * size + x * size / kInput] - 10.0f;
    }
    ncnn::Mat out;
    ncnn::Net net;
    if (!load(net, embedded::roto_mem_encoder_param(), embedded::roto_mem_encoder_weights(), gpu)) return false;
    auto ex = net.create_extractor();
    ex.set_blob_allocator(&allocator);
    ex.set_workspace_allocator(&allocator);
    if (ex.input("in0", pixels) || ex.input("in1", mask) || ex.extract("out0", out) ||
        out.w != side || out.h != side || out.c != 64 || out.elempack != 1 || out.elemsize != sizeof(f32)) return false;
    auto it = std::min_element(memory_.begin(), memory_.end(), [](const auto& a, const auto& b) { return a.stamp < b.stamp; });
    it->identity = 0;
    it->tokens.resize(kGrid * kGrid * 64);
    for (u32 c = 0; c < 64; ++c) {
        const f32* plane = out.channel(c);
        for (u32 p = 0; p < kGrid * kGrid; ++p) it->tokens[p * 64 + c] = plane[p];
    }
    it->identity = identity;
    it->frame = frame;
    it->object = object;
    it->hasObject = hasObject;
    it->stamp = ++stamp_;
    return true;
}

bool RotoClick::track(const u8* rgb, u32 size, u64 identity, std::span<const i64> frames,
                      ReadMemoryFrame read, void* user, std::vector<f32>& out, bool preferGpu) try {
    if (!rgb || !size || !read || frames.empty() || frames.size() > kMemoryFrames || !embedded::roto_mem_tables()) return false;
    std::lock_guard lock(mutex_);
    featuresKey_ = 0;
    const auto run = [&](bool gpu) {
        for (const i64 frame : frames)
            if (!remember(identity, frame, size, gpu, read, user)) return false;
        if (!encode(rgb, gpu)) return false;
        {
            Budget allocator;
            constexpr u32 positions = kGrid * kGrid;
            std::array<const Memory*, kMemoryFrames> slices{};
            const u32 spatialRows = static_cast<u32>(positions * frames.size());
            u32 objectRows = 0;
            for (u32 i = 0; i < frames.size(); ++i) {
                const auto it = std::find_if(memory_.begin(), memory_.end(), [&](const auto& slice) {
                    return slice.identity == identity && slice.frame == frames[i] && !slice.tokens.empty();
                });
                if (it == memory_.end()) return false;
                slices[i] = &*it;
                if (it->hasObject) objectRows += 4;
            }
            const int rows = static_cast<int>(spatialRows + objectRows);
            const int g = static_cast<int>(kGrid);
            ncnn::Mat pixels(g, g, static_cast<int>(kChannels), sizeof(f32), &allocator);
            ncnn::Mat memory(64, rows, sizeof(f32), &allocator), position(64, rows, sizeof(f32), &allocator);
            ncnn::Mat cosine(128, rows, sizeof(f32), &allocator), sine(128, rows, sizeof(f32), &allocator);
            if (pixels.empty() || memory.empty() || position.empty() || cosine.empty() || sine.empty()) return false;
            for (u32 c = 0; c < kChannels; ++c)
                std::copy_n(features_.data() + c * positions, positions, static_cast<f32*>(pixels.channel(c)));
            const auto* table = reinterpret_cast<const f32*>(embedded::roto_mem_tables());
            const f32* temporal = table + positions * 64;
            const f32* cosTable = temporal + 7 * 64;
            const f32* sinTable = cosTable + positions * 128;
            u32 objectRow = spatialRows;
            for (u32 i = 0; i < frames.size(); ++i) {
                const Memory& slice = *slices[i];
                if (slice.hasObject) for (u32 j = 0; j < 4; ++j, ++objectRow) {
                    std::copy_n(slice.object.data() + j * 64, 64, memory.row(objectRow));
                    std::fill_n(position.row(objectRow), 64, 0.0f);
                    std::fill_n(cosine.row(objectRow), 128, 1.0f);
                    std::fill_n(sine.row(objectRow), 128, 0.0f);
                }
                const u32 start = i * positions;
                const u32 age = i == 0 ? 6u : static_cast<u32>(frames.size() - i - 1);
                for (u32 p = 0; p < positions; ++p) {
                    const u32 row = start + p;
                    std::copy_n(slice.tokens.data() + p * 64, 64, memory.row(row));
                    auto* pos = position.row(row);
                    for (u32 j = 0; j < 64; ++j) pos[j] = table[p * 64 + j] + temporal[age * 64 + j];
                    std::copy_n(cosTable + p * 128, 128, cosine.row(row));
                    std::copy_n(sinTable + p * 128, 128, sine.row(row));
                }
            }
            ncnn::Mat conditioned;
            ncnn::Net net;
            if (!load(net, embedded::roto_mem_attention_param(), embedded::roto_mem_attention_weights(), gpu)) return false;
            auto ex = net.create_extractor();
            ex.set_blob_allocator(&allocator);
            ex.set_workspace_allocator(&allocator);
            if (ex.input("in0", pixels) || ex.input("in1", memory) || ex.input("in2", position)
                || ex.input("in3", cosine) || ex.input("in4", sine) || ex.extract("out0", conditioned)
                || conditioned.w != g || conditioned.h != g || conditioned.c != static_cast<int>(kChannels)
                || conditioned.elempack != 1 || conditioned.elemsize != sizeof(f32)) return false;
            for (u32 c = 0; c < kChannels; ++c)
                std::copy_n(static_cast<const f32*>(conditioned.channel(c)), positions, features_.data() + c * positions);
        }
        return decode(nullptr, 0, size, out, gpu);
    };
    if (run(preferGpu)) {
        AUREA_LOG_INFO("Rotobrush: EfficientTAM temporal com %zu referencias", frames.size());
        return true;
    }
    if (!preferGpu) return false;
    for (auto& slice : memory_) { slice.identity = 0; slice.tokens.clear(); }
    return run(false);
} catch (const std::bad_alloc&) {
    AUREA_LOG_WARN("Roto: memoria insuficiente para o rastreamento temporal");
    return false;
}

void RotoClick::clear() noexcept {
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return;
    featuresKey_ = 0;
    std::vector<f32>().swap(features_);
    for (auto& slice : memory_) slice = {};
}

} // namespace aurea::ai
