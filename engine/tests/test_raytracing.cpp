// =============================================================================
//  1.2.0 F2 — Traçado de raios (beta): o que não precisa de GPU.
//
//  Os níveis (Médio/Alto) e a tradução dos shaders novos — o pbr_rt.frag e o
//  rt_probe.frag — para GLES (ESSL 3.10) e Metal, pelo mesmo tradutor dos
//  backends: o celular sem Vulkan recebe a mesma fonte. Os quadros de aceite
//  ficam em RayTracingGpu.inl (test_gpu.cpp); a gravação, em test_serialization.
// =============================================================================
#include "TestFramework.hpp"

#include "ShaderTranslate.hpp"
#include "aurea/render/RuntimeShaders.hpp"
#include "aurea/scene3d/SceneRenderer.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace aurea;
namespace fs = std::filesystem;

namespace {

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

/// O #include "..." do glslc, recursivo (os shaders do motor não usam <>).
std::string expand(const fs::path& path) {
    std::istringstream input(read_file(path));
    std::string result;
    for (std::string line; std::getline(input, line);) {
        const auto first = line.find_first_not_of(" \t");
        if (first != std::string::npos && line.compare(first, 8, "#include") == 0) {
            const auto quote = line.find('"', first + 8);
            const auto end = quote == std::string::npos ? quote : line.find('"', quote + 1);
            if (quote != std::string::npos && end != std::string::npos) {
                result += expand(path.parent_path() / line.substr(quote + 1, end - quote - 1));
                result += '\n';
                continue;
            }
        }
        result += line + '\n';
    }
    return result;
}

fs::path shaders_dir() { return fs::path(AUREA_TEST_DATA_DIR).parent_path().parent_path() / "shaders"; }

} // namespace

AUREA_TEST(Scene3DRayTracing, TiersGrowFromMediumToHighAndOffIsZero) {
    const auto off = scene3d::ray_tracing_tier(0), medium = scene3d::ray_tracing_tier(1), high = scene3d::ray_tracing_tier(2);
    AUREA_CHECK(off.faceSize == 0);
    AUREA_CHECK(medium.faceSize == 128 && high.faceSize == 256);
    AUREA_CHECK(medium.reflectionSteps < high.reflectionSteps && medium.diffuseDirections < high.diffuseDirections);
    AUREA_CHECK(medium.localPcfTaps < high.localPcfTaps && medium.sunPcfTaps <= high.sunPcfTaps);
    // O shader marcha até 32 passos e 8 direções; o PCSS local até 16 + 32.
    AUREA_CHECK(high.reflectionSteps <= 32 && high.diffuseDirections <= 8 && high.diffuseSteps <= 32);
    AUREA_CHECK(high.localBlockerTaps <= 16 && high.localPcfTaps <= 32);
}

AUREA_TEST(ShaderTranslate, RayTracingScene3DShadersTranslateForGlesAndMetal) {
    if (!runtime_shaders::compiler_available()) {
        std::printf("(runtime shader compiler unavailable) ");
        return;
    }
    struct Case { const char* file; const char* entry; };
    for (const Case c : {Case{"scene3d/pbr/pbr_rt.frag", "fs_main"}, Case{"scene3d/post/rt_probe.frag", "fs_main"},
                         Case{"scene3d/pbr/pbr.frag", "fs_main"}}) {
        const std::string source = expand(shaders_dir() / c.file);
        AUREA_CHECK(!source.empty());
        const runtime_shaders::SourcePart parts[]{{c.file, source}};
        std::vector<u32> spirv;
        std::string error;
        const bool compiled = runtime_shaders::compile_glsl(ShaderStage::Fragment, parts, spirv, error);
        AUREA_CHECK_MSG(compiled, error.c_str());
        if (!compiled) continue;
        std::string essl, msl;
        AUREA_CHECK_MSG(xlate::spirv_to_essl(spirv.data(), spirv.size(), essl, error), error.c_str());
        AUREA_CHECK(essl.find("#version 310 es") != std::string::npos);
        if (xlate::msl_available()) {
            u32 group[3]{};
            AUREA_CHECK_MSG(xlate::spirv_to_msl(spirv.data(), spirv.size(), c.entry, 0xffffffffu, group, msl, error),
                            error.c_str());
            AUREA_CHECK(!msl.empty());
        }
        std::printf("\n    %s: ESSL %zu bytes, MSL %zu bytes", c.file, essl.size(), msl.size());
    }
}
