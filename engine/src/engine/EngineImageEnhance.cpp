// =============================================================================
//  Aurea / engine / EngineImageEnhance.cpp
//
//  AureaEnchance Image 1.0: a foto da camada pela rede de fotos
//  (ai::PhotoEnhancer), numa thread própria, com progresso e cancelamento. O
//  resultado fica guardado até aplicar ou descartar; aplicar grava um PNG em
//  Media/enhanced e troca a imagem da camada num único Desfazer, na mesma caixa.
// =============================================================================
#include "aurea/Engine.hpp"

#include "aurea/ai/PhotoEnhancer.hpp"
#include "aurea/export/ImageEncode.hpp"
#include "aurea/media/ImageCache.hpp"
#include "aurea/media/ImageResample.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/MediaStorage.hpp"
#include "aurea/render/Renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <thread>

namespace aurea {

struct Engine::ImageEnhanceState {
    mutable std::mutex mutex;            ///< tudo abaixo, menos os atômicos
    std::mutex startMutex;               ///< um start/shutdown por vez
    std::thread thread;
    std::atomic<bool> cancel{false};
    std::atomic<f32> progress{0.0f};
    ImageEnhanceStatus status{};
    u64 asset = 0;                       ///< a mídia que a camada tinha no início
    std::string name;
    /// O original e o resultado (RGBA8 reto). Quem lê segura o ponteiro.
    std::shared_ptr<const ImagePixels> before, after;
};
void Engine::ImageEnhanceStateDeleter::operator()(ImageEnhanceState* s) const noexcept { delete s; }

Engine::ImageEnhanceState* Engine::image_enhance_state() const noexcept {
    std::call_once(imageEnhanceOnce_, [this] { imageEnhance_.reset(new (std::nothrow) ImageEnhanceState); });
    return imageEnhance_.get();
}

bool Engine::image_enhance_available() noexcept { return ai::PhotoEnhancer::available(); }

Status Engine::image_enhance_start(u64 layerId, u32 scale) noexcept try {
    if (!image_enhance_available()) return Status{Errc::NotSupported, "a rede de fotos nao esta neste build"};
    if (scale != 2 && scale != 4) return Errc::InvalidArgument;
    ImageEnhanceState* s = image_enhance_state();
    if (!s) return Errc::OutOfMemory;
    std::lock_guard<std::mutex> starting(s->startMutex);
    {
        std::lock_guard<std::mutex> l(s->mutex);
        if (s->status.state == ImageEnhanceStatus::Running) return Status{Errc::InvalidState, "ja ha uma foto em andamento"};
    }
    if (s->thread.joinable()) s->thread.join();

    std::shared_ptr<const ImagePixels> header;
    std::string path, name;
    bool oriented = false;
    u64 assetKey = 0;
    {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        const Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* l = comp ? comp->layer(LayerId::unpack(layerId)) : nullptr;
        if (!l || l->kind != LayerKind::Image) return Status{Errc::NotFound, "a camada nao e uma imagem"};
        if (l->locked) return Status{Errc::InvalidState, "camada bloqueada"};
        const Asset* asset = project_->asset(l->source);
        const auto it = images_.find(l->source.pack());
        if (!asset || it == images_.end() || !it->second) return Status{Errc::NotFound, "imagem da camada ausente"};
        header = it->second;
        assetKey = l->source.pack();
        path = resolve_asset_path(asset->sourcePath);
        name = asset->name;
        oriented = asset->profile.profile == image::kDisplayOriented;
    }
    {
        std::lock_guard<std::mutex> l(s->mutex);
        s->before.reset();
        s->after.reset();
        s->asset = assetKey;
        s->name = name;
        s->status = ImageEnhanceStatus{};
        s->status.state = ImageEnhanceStatus::Running;
        s->status.layer = layerId;
        s->status.scale = scale;
    }
    s->cancel.store(false, std::memory_order_release);
    s->progress.store(0.0f, std::memory_order_release);
    const auto finish = [s](Status st) {
        // Cancelar sempre vale, mesmo no último instante: a tela já fechou.
        if (s->cancel.load(std::memory_order_acquire)) st = Status{Errc::Cancelled};
        std::lock_guard<std::mutex> l(s->mutex);
        s->status.state = st.ok() ? ImageEnhanceStatus::Ready
                        : st.code() == Errc::Cancelled ? ImageEnhanceStatus::Cancelled : ImageEnhanceStatus::Failed;
        s->status.error = st.code();
        if (!st.ok()) { s->before.reset(); s->after.reset(); }
    };
    try {
        s->thread = std::thread([this, s, scale, header, path, oriented, finish]() noexcept {
            try {
                // O arquivo inteiro, quando é a mesma foto: a residente pode estar reduzida.
                auto before = std::make_shared<ImagePixels>();
                ImagePixels file;
                const u32 rw = header->width, rh = header->height;
                if (!path.empty() && decode_stored_image(path, file, this) && file.width && file.height &&
                    file.rgba.size() == static_cast<usize>(file.width) * file.height * 4) {
                    const u8 o = oriented ? file.orientation : u8{1};
                    const image::Size full = image::oriented_size(file.width, file.height, o < 1 || o > 8 ? u8{1} : o);
                    const ai::PhotoPlan fit = ai::plan_photo(full.width, full.height, scale);
                    if (fit.valid() && (full.width > rw || full.height > rh) && image::same_picture_larger(full.width, full.height, rw, rh)) {
                        // Maior que o resultado: entra já no tamanho dele.
                        const image::Size use{std::min(full.width, fit.outWidth), std::min(full.height, fit.outHeight)};
                        if (image::make_display_pixels(file.rgba.data(), file.width, file.height, o, use, before->rgba)) {
                            before->width = use.width;
                            before->height = use.height;
                        }
                    }
                    file = ImagePixels{};
                }
                if (before->rgba.empty()) {
                    const auto resident = load_image_pixels(header);
                    if (!resident || resident->rgba.size() != static_cast<usize>(rw) * rh * 4) { finish(Status{Errc::NotFound}); return; }
                    before->width = rw;
                    before->height = rh;
                    before->rgba = resident->rgba;
                }
                {   // A tela mostra o original enquanto a rede trabalha.
                    std::lock_guard<std::mutex> l(s->mutex);
                    s->status.sourceWidth = before->width;
                    s->status.sourceHeight = before->height;
                    s->before = before;
                }
                auto after = std::make_shared<ImagePixels>();
                ai::PhotoPlan plan;
                ai::PhotoEnhancer::Report report;
                const Status done = ai::PhotoEnhancer::run(
                    before->rgba.data(), before->width, before->height, scale, s->cancel,
                    [](void* c, f32 f) { static_cast<ImageEnhanceState*>(c)->progress.store(f, std::memory_order_release); }, s,
                    after->rgba, plan, &report);
                if (done.ok()) {
                    after->width = plan.outWidth;
                    after->height = plan.outHeight;
                    std::lock_guard<std::mutex> l(s->mutex);
                    s->status.sourceWidth = before->width;
                    s->status.sourceHeight = before->height;
                    s->status.width = plan.outWidth;
                    s->status.height = plan.outHeight;
                    s->status.gpu = report.gpu;
                    s->status.milliseconds = report.milliseconds;
                    s->before = std::move(before);
                    s->after = std::move(after);
                }
                finish(done);
            } catch (const std::bad_alloc&) { finish(Errc::OutOfMemory); }
            catch (...) { finish(Errc::InvalidState); }
        });
    } catch (...) { finish(Errc::OutOfMemory); return Errc::OutOfMemory; }
    return OkStatus;
} catch (...) {
    return Errc::OutOfMemory;
}

void Engine::image_enhance_cancel() noexcept {
    if (ImageEnhanceState* s = image_enhance_state()) s->cancel.store(true, std::memory_order_release);
}

ImageEnhanceStatus Engine::image_enhance_status() const noexcept {
    const ImageEnhanceState* s = image_enhance_state();
    if (!s) return {};
    std::lock_guard<std::mutex> l(s->mutex);
    ImageEnhanceStatus out = s->status;
    out.progress = s->progress.load(std::memory_order_acquire);
    return out;
}

bool Engine::image_enhance_preview(bool enhanced, u32 maxSide, ImagePixels& out) const noexcept try {
    const ImageEnhanceState* s = image_enhance_state();
    if (!s || maxSide < 16) return false;
    std::shared_ptr<const ImagePixels> before, after;
    {
        std::lock_guard<std::mutex> l(s->mutex);
        before = s->before;
        after = s->after;
    }
    if (!before || (enhanced && !after)) return false;
    if (!after) {   // ainda trabalhando: o original no tamanho dele
        const f64 fit = std::min(1.0, static_cast<f64>(maxSide) / std::max(before->width, before->height));
        out.width = std::max(1u, static_cast<u32>(std::lround(before->width * fit)));
        out.height = std::max(1u, static_cast<u32>(std::lround(before->height * fit)));
        out.orientation = 1;
        if (out.width == before->width && out.height == before->height) { out.rgba = before->rgba; return true; }
        out.rgba.resize(static_cast<usize>(out.width) * out.height * 4);
        return image::resample_area(before->rgba.data(), before->width, before->height, out.rgba.data(), out.width, out.height);
    }
    // As duas saem do mesmo tamanho: a tela só desliza uma sobre a outra.
    const f64 k = std::min(1.0, static_cast<f64>(maxSide) / std::max(after->width, after->height));
    const u32 w = std::max(1u, static_cast<u32>(std::lround(after->width * k))), h = std::max(1u, static_cast<u32>(std::lround(after->height * k)));
    std::vector<u8> full;
    const u8* src = after->rgba.data();
    if (!enhanced) {
        full = after->rgba;   // só para o tamanho e o alfa; a cor vem do original
        if (!ai::PhotoEnhancer::blend(before->rgba.data(), before->width, before->height, 0.0f, full, after->width, after->height)) return false;
        src = full.data();
    }
    out.width = w;
    out.height = h;
    out.orientation = 1;
    if (w == after->width && h == after->height) { out.rgba.assign(src, src + static_cast<usize>(w) * h * 4); return true; }
    out.rgba.resize(static_cast<usize>(w) * h * 4);
    return image::resample_area(src, after->width, after->height, out.rgba.data(), w, h);
} catch (...) {
    return false;
}

Status Engine::image_enhance_apply(f32 amount) noexcept try {
    ImageEnhanceState* s = image_enhance_state();
    if (!s) return Errc::OutOfMemory;
    std::lock_guard<std::mutex> starting(s->startMutex);
    std::shared_ptr<const ImagePixels> before, after;
    u64 layer = 0, asset = 0;
    std::string name;
    {
        std::lock_guard<std::mutex> l(s->mutex);
        if (s->status.state != ImageEnhanceStatus::Ready || !s->before || !s->after) return Status{Errc::InvalidState, "nenhum resultado pronto"};
        before = s->before;
        after = s->after;
        layer = s->status.layer;
        asset = s->asset;
        name = s->name;
    }
    if (config_.documentsDirectory.empty()) return Status{Errc::NotSupported, "sem pasta para guardar a foto"};
    const auto same = [&] {
        std::lock_guard<std::mutex> lock(modelMutex_);
        drain_commands_locked();
        const Composition* comp = project_ ? current_composition() : nullptr;
        const Layer* l = comp ? comp->layer(LayerId::unpack(layer)) : nullptr;
        return l && l->kind == LayerKind::Image && !l->locked && l->source.pack() == asset;
    };
    if (!same()) return Status{Errc::NotFound, "a imagem da camada mudou"};
    ImagePixels px;
    px.width = after->width;
    px.height = after->height;
    px.rgba = after->rgba;
    if (!ai::PhotoEnhancer::blend(before->rgba.data(), before->width, before->height, amount, px.rgba, px.width, px.height)) return Errc::OutOfMemory;
    bool alpha = false;
    for (usize i = 3; i < px.rgba.size() && !alpha; i += 4) alpha = px.rgba[i] != 255;
    std::vector<u8> png;
    const Status encoded = encode_png(px.rgba.data(), px.width, px.height, alpha, png);
    if (!encoded.ok()) return encoded;
    const std::filesystem::path dir = std::filesystem::u8path(config_.documentsDirectory + "/Media/enhanced");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return Status{Errc::IoError, "sem pasta para guardar a foto"};
    char file[64];
    std::snprintf(file, sizeof(file), "%016llx.png", static_cast<unsigned long long>(storage::content_hash(png.data(), png.size())));
    const auto outU8 = (dir / file).u8string();
    const std::string outPath(reinterpret_cast<const char*>(outU8.data()), outU8.size());
    const Status written = fileio::write_atomic(outPath, png.data(), png.size());
    if (!written.ok()) return written;
    png = {};
    if (!same()) return Status{Errc::NotFound, "a imagem da camada mudou"};
    const Result<u64> swapped = replace_layer_image_pixels(layer, std::move(px), name.c_str(), outPath.c_str());
    if (!swapped.ok()) return swapped.status();
    std::lock_guard<std::mutex> l(s->mutex);
    s->before.reset();
    s->after.reset();
    s->status = ImageEnhanceStatus{};
    return OkStatus;
} catch (...) {
    return Errc::OutOfMemory;
}

void Engine::image_enhance_discard() noexcept {
    ImageEnhanceState* s = image_enhance_state();
    if (!s) return;
    s->cancel.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> l(s->mutex);
    if (s->status.state == ImageEnhanceStatus::Running) return;   // a thread solta ao sair
    s->before.reset();
    s->after.reset();
    s->status = ImageEnhanceStatus{};
}

void Engine::image_enhance_shutdown() noexcept {
    ImageEnhanceState* s = image_enhance_state();
    if (!s) return;
    s->cancel.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> starting(s->startMutex);
    if (s->thread.joinable()) s->thread.join();
    std::lock_guard<std::mutex> l(s->mutex);
    s->before.reset();
    s->after.reset();
    s->status = ImageEnhanceStatus{};
}

} // namespace aurea
