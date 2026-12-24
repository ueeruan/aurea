#include "aurea/scene3d/EnvironmentJob.hpp"
#include "aurea/core/Log.hpp"

#include <utility>

namespace aurea::scene3d {
namespace {
EnvironmentMaps build_maps(const HdriPixels* pixels, const EnvironmentQuality& quality) {
    if (pixels && pixels->width > 0 && !pixels->rgb.empty())
        return build_environment_from_equirect(pixels->rgb.data(), pixels->width, pixels->height, quality);
    return build_studio_environment(quality);
}
} // namespace

bool start_environment_job(std::future<EnvironmentMaps>& job, std::shared_ptr<const HdriPixels> pixels,
                           const EnvironmentQuality& quality, void (*beforeBuild)(void*), void* probeContext) noexcept {
    if (job.valid()) return false;
    try {
        job = std::async(std::launch::async, [pixels = std::move(pixels), quality, beforeBuild, probeContext] {
            if (beforeBuild) beforeBuild(probeContext);
            return build_maps(pixels.get(), quality);
        });
        return true;
    } catch (...) {
        AUREA_LOG_WARN("3D: nao foi possivel iniciar o ambiente do objeto");
        return false;
    }
}

bool take_environment_job(std::future<EnvironmentMaps>& job, EnvironmentMaps& maps) noexcept {
    if (!job.valid()) return false;
    try {
        maps = job.get();
        return true;
    } catch (...) {
        AUREA_LOG_WARN("3D: ambiente do objeto nao foi gerado");
        return false;
    }
}

bool build_environment_now(const std::shared_ptr<const HdriPixels>& pixels, const EnvironmentQuality& quality,
                           EnvironmentMaps& maps) noexcept {
    try {
        maps = build_maps(pixels.get(), quality);
        return true;
    } catch (...) {
        AUREA_LOG_WARN("3D: sem memoria para gerar o ambiente");
        return false;
    }
}

} // namespace aurea::scene3d
