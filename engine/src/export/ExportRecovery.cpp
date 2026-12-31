#include "aurea/export/ExportRecovery.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/Serialization.hpp"
#include "aurea/core/Log.hpp"
#include "aurea/core/Time.hpp"
#include "aurea/media/ImageSequence.hpp"
#include "aurea/scene3d/Shape3D.hpp"
#include "aurea/scene3d/Text3D.hpp"
#include "aurea/scene3d/Image3D.hpp"
#include "aurea/scene3d/Terrain.hpp"
#include "aurea/text/FontManager.hpp"
#include "cgltf.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <new>
#include <unordered_set>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace aurea::export_recovery {
namespace {
constexpr u32 kMagic = 0x43455241; // AREC, little endian.
constexpr u32 kVersion = 1;
// Uma sequência de imagens tem um arquivo por quadro: 65536 cobrem 45 min a
// 24 fps (o teto de 4 MB do manifesto abaixo continua valendo).
constexpr u32 kMaxDependencies = 65536;
constexpr usize kMaxPathBytes = 32768;
constexpr usize kMaxGltfJsonBytes = 8ull << 20;

u64 hash_bytes(const u8* p, usize n, u64 h = 1469598103934665603ull) noexcept {
    for (usize i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}
std::string utf8(const std::filesystem::path& p) {
    const auto s = p.u8string();
    return {reinterpret_cast<const char*>(s.data()), s.size()};
}
bool unsupported_uri(const std::string& p) noexcept {
    const auto colon = p.find(':');
    const auto slash = p.find_first_of("/\\");
    // A colon inside an absolute file path is a legal filename on Android/iOS,
    // not a URI scheme. Only a scheme before the first separator is rejected.
    return colon != std::string::npos && (slash == std::string::npos || colon < slash) && !(colon == 1 && p.size() > 2 &&
        ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')));
}
struct PathIndex {
    std::unordered_set<std::string> files;
    std::unordered_set<std::string> uris;
};

Status add_path(Package& package, PathIndex& index, std::string& path, const PathResolver& resolve,
                bool allowUri = false) {
    if (path.empty()) return OkStatus;
    std::string real = resolve ? resolve(path) : path;
    // Sem recuperação (0.2.4, C3): a plataforma valida a URI e a devolve como
    // está; o decoder a abre pelo fd. Não vira dependência verificada.
    if (allowUri && !real.empty() && real.rfind("file://", 0) != 0 && unsupported_uri(real)) {
        if (index.uris.insert(real).second) package.uriSources.push_back(real);
        path = std::move(real);
        return OkStatus;
    }
    if (real.rfind("file://", 0) == 0) {
        real.erase(0, 7);
        if (real.rfind("localhost/", 0) == 0) real.erase(0, 9);
        if (real.empty() || real.front() != '/') return allowUri ? Errc::MediaSourceMissing : Errc::NotSupported;
        std::string decoded;
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
            return -1;
        };
        for (usize i = 0; i < real.size(); ++i) {
            if (real[i] != '%') { decoded.push_back(real[i]); continue; }
            if (i + 2 >= real.size()) return Errc::InvalidArgument;
            const int a = hex(real[i + 1]), b = hex(real[i + 2]);
            if (a < 0 || b < 0 || !(a * 16 + b)) return Errc::InvalidArgument;
            decoded.push_back(static_cast<char>(a * 16 + b)); i += 2;
        }
#if defined(_WIN32)
        if (decoded.size() > 3 && decoded[0] == '/' && decoded[2] == ':') decoded.erase(0, 1);
#endif
        real = std::move(decoded);
    }
    // Sem recuperacao, caminho que nao resolve e midia ausente: "nao suportado"
    // fazia a tela culpar a resolucao (E0-6-3 num projeto de 720x720).
    if (allowUri && real.empty()) return Status{Errc::MediaSourceMissing, "uma midia do projeto nao tem mais arquivo"};
    if (real.empty() || unsupported_uri(real))
        return Status{Errc::NotSupported, "recuperacao exige fontes em arquivos persistentes"};
    std::error_code ec;
    auto absolute = std::filesystem::absolute(std::filesystem::u8path(real), ec).lexically_normal();
    if (ec) return Errc::IoError;
    path = utf8(absolute);
    if (path.size() > kMaxPathBytes)
        return Status{Errc::OutOfRange, "caminho da midia excede o limite do snapshot de exportacao"};
    if (index.files.insert(path).second) {
        if (package.dependencies.size() >= kMaxDependencies)
            return Status{Errc::OutOfRange, "numero de fontes excede o limite do snapshot de exportacao"};
        package.dependencies.push_back({path, 0, 0});
    }
    return OkStatus;
}
/// Hash do conteúdo inteiro, em fluxo: quatro faixas FNV-1a independentes
/// sobre palavras de 64 bits (o multiplicador de uma não espera o da outra) e
/// a cauda byte a byte. Detecta mudança acidental como o FNV por byte, ~8x
/// mais rápido — o export de um vídeo de 4 GB não fica minutos em "Preparando".
struct ContentHash {
    std::array<u64, 4> lane{1469598103934665603ull, 0x84222325cbf29ce4ull, 0x9e3779b97f4a7c15ull, 0xc2b2ae3d27d4eb4full};
    u64 tail = 1469598103934665603ull;
    void add(const u8* p, usize n) noexcept {
        constexpr u64 prime = 1099511628211ull;
        usize i = 0;
        for (; i + 32 <= n; i += 32) {
            for (usize k = 0; k < 4; ++k) {
                u64 word;
                std::memcpy(&word, p + i + 8 * k, 8);
                lane[k] = (lane[k] ^ word) * prime;
            }
        }
        tail = hash_bytes(p + i, n - i, tail);
    }
    [[nodiscard]] u64 value(u64 total) const noexcept {
        u64 h = hash_bytes(reinterpret_cast<const u8*>(lane.data()), sizeof(lane), tail);
        return hash_bytes(reinterpret_cast<const u8*>(&total), sizeof(total), h);
    }
};

Status fingerprint(const std::string& path, Dependency& out, const std::atomic<bool>* cancel = nullptr,
                   const FingerprintProgress* progress = nullptr) {
    std::error_code ec;
    const auto file = std::filesystem::u8path(path);
    if (!std::filesystem::is_regular_file(file, ec)) return Errc::MediaSourceMissing;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return Errc::IoError;
    const auto time = std::filesystem::last_write_time(file, ec);
    if (ec) return Errc::IoError;
    std::unique_ptr<std::FILE, decltype(&std::fclose)> f(fileio::open_file(path, "rb"), &std::fclose);
    if (!f) return Errc::MediaSourceMissing;
    // 64 KiB fixos, na pilha da chamada: a memória não cresce com a fonte.
    // Só o tamanho do bloco é múltiplo de 32: a divisão em faixas não depende
    // de onde cada fread parou (a cauda só existe no último bloco).
    std::array<u8, 65536> bytes{};
    u64 total = 0;
    ContentHash hash;
    for (;;) {
        if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
        usize n = 0;
        while (n < bytes.size()) {
            const usize got = std::fread(bytes.data() + n, 1, bytes.size() - n, f.get());
            if (!got) break;
            n += got;
        }
        total += n; hash.add(bytes.data(), n);
        if (progress) {
            if (progress->bytesDone) progress->bytesDone->fetch_add(n, std::memory_order_relaxed);
            if (progress->heartbeatNs) progress->heartbeatNs->store(monotonic_ns(), std::memory_order_release);
        }
        if (n != bytes.size()) {
            if (std::ferror(f.get())) return Errc::IoError;
            break;
        }
    }
    const u64 h = hash.value(total);
    if (total != size || std::filesystem::file_size(file, ec) != size || ec ||
        std::filesystem::last_write_time(file, ec) != time || ec)
        return Status{Errc::InvalidState, "fonte alterada durante a verificacao da recuperacao"};
    out = {path, total, h};
    return OkStatus;
}

// cgltf parses only the bounded JSON chunk here, never the model's binary
// payload. External image and buffer URIs must be fingerprinted too.
Status add_gltf_dependencies(Package& package, PathIndex& index, const std::string& source) {
    const auto file = std::filesystem::u8path(source);
    std::string ext = utf8(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    // FBX e OBJ (o app importa os quatro formatos) sao congelados pelo proprio
    // arquivo, ja impresso em add_path; so o glTF declara dependencias externas
    // que precisam da mesma verificacao. Recusar aqui fazia TODO export com
    // modelo FBX/OBJ falhar na largada ("nao iniciou") desde o export V2.
    if (ext == ".fbx" || ext == ".obj") return OkStatus;
    if (ext != ".gltf" && ext != ".glb")
        return Status{Errc::NotSupported, "recuperacao de modelos requer glTF, GLB, FBX ou OBJ"};
    std::vector<u8> json;
    if (ext == ".gltf") {
        if (!fileio::read_all(source, json, kMaxGltfJsonBytes)) return Errc::MediaSourceMissing;
    } else {
        std::unique_ptr<std::FILE, decltype(&std::fclose)> f(fileio::open_file(source, "rb"), &std::fclose);
        if (!f) return Errc::MediaSourceMissing;
        std::array<u8, 20> h{};
        if (std::fread(h.data(), 1, h.size(), f.get()) != h.size()) return Errc::CorruptData;
        auto u32at = [&](usize i) { return u32(h[i]) | (u32(h[i+1]) << 8) | (u32(h[i+2]) << 16) | (u32(h[i+3]) << 24); };
        const u32 n = u32at(12);
        if (u32at(0) != 0x46546c67 || u32at(4) != 2 || u32at(16) != 0x4e4f534a || n == 0 || n > kMaxGltfJsonBytes)
            return Errc::CorruptData;
        json.resize(n);
        if (std::fread(json.data(), 1, n, f.get()) != n) return Errc::CorruptData;
    }
    cgltf_options options{};
    options.type = cgltf_file_type_gltf;
    cgltf_data* raw = nullptr;
    if (cgltf_parse(&options, json.data(), json.size(), &raw) != cgltf_result_success)
        return Errc::CorruptData;
    std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(raw, &cgltf_free);
    auto addUri = [&](const char* uri) -> Status {
        if (!uri || std::strncmp(uri, "data:", 5) == 0) return OkStatus;
        std::string decoded(uri);
        decoded.resize(cgltf_decode_uri(decoded.data()));
        if (decoded.empty() || unsupported_uri(decoded)) return Errc::NotSupported;
        auto path = utf8(file.parent_path() / std::filesystem::u8path(decoded));
        return add_path(package, index, path, {});
    };
    for (usize i = 0; i < data->buffers_count; ++i) if (const Status s = addUri(data->buffers[i].uri); !s.ok()) return s;
    for (usize i = 0; i < data->images_count; ++i) if (const Status s = addUri(data->images[i].uri); !s.ok()) return s;
    return OkStatus;
}

Status clone(const std::vector<u8>& bytes, std::unique_ptr<Project>& out) {
    auto project = std::make_unique<Project>();
    LoadReport report;
    const Status s = ProjectSerializer::load_bytes(*project, bytes.data(), bytes.size(), LoadOptions{}, &report);
    if (!s.ok()) return s;
    if (report.partial || !report.sectionsSkipped.empty() ||
        std::count(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Project) != 1 ||
        std::count(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Timeline) != 1 ||
        std::count(report.sectionsRead.begin(), report.sectionsRead.end(), SectionKind::Assets) != 1)
        return Errc::ProjectCorrupted;
    out = std::move(project);
    return OkStatus;
}
struct Writer {
    std::vector<u8> bytes;
    void u32v(u32 x) { for (u32 i = 0; i < 4; ++i) bytes.push_back(static_cast<u8>(x >> (i*8))); }
    void u64v(u64 x) { for (u32 i = 0; i < 8; ++i) bytes.push_back(static_cast<u8>(x >> (i*8))); }
    void string(const std::string& s) { u32v(static_cast<u32>(s.size())); bytes.insert(bytes.end(), s.begin(), s.end()); }
};
struct Reader {
    const u8* p; usize n; usize at = 0; bool ok = true;
    u64 integer(usize size) { if (at > n || size > n - at) { ok = false; return 0; } u64 x = 0; for (usize i = 0; i < size; ++i) x |= u64(p[at++]) << (8*i); return x; }
    u32 u32v() { return static_cast<u32>(integer(4)); }
    u64 u64v() { return integer(8); }
    std::string string() { const u32 size = u32v(); if (!ok || size > kMaxPathBytes || at > n || size > n - at) { ok = false; return {}; } std::string s(reinterpret_cast<const char*>(p + at), size); at += size; if (s.find('\0') != std::string::npos) ok = false; return s; }
};
void settings_write(Writer& w, const ExportSettings& s) {
    w.u32v(s.width); w.u32v(s.height); w.u64v(std::bit_cast<u64>(s.fps));
    w.u32v(static_cast<u32>(s.videoCodec)); w.u32v(s.videoBitrateMbps); w.u32v(s.rateMode); w.u32v(s.keyframeIntervalFrames);
    w.u32v(static_cast<u32>(s.audioCodec)); w.u32v(s.audioBitrateKbps); w.u32v(s.audioSampleRate); w.u32v(s.audioChannels);
    w.u32v(s.container); w.u32v(static_cast<u32>(s.outputColorSpace)); w.u32v(s.toneMapToSdr);
    w.u32v(s.parallelSegments); w.u32v(s.motionBlurSamples); w.u32v(s.opticalFlowQuality); w.u32v(std::bit_cast<u32>(s.scale));
    w.u32v(s.dither); w.u32v(s.aiUpscale); w.u32v(s.trimToContent); w.u32v(s.quality); w.u32v(s.safeMode);
}
ExportSettings settings_read(Reader& r) {
    ExportSettings s;
    s.width = r.u32v(); s.height = r.u32v(); s.fps = std::bit_cast<f64>(r.u64v());
    s.videoCodec = static_cast<ExportCodec>(r.u32v()); s.videoBitrateMbps = r.u32v(); s.rateMode = r.u32v(); s.keyframeIntervalFrames = r.u32v();
    s.audioCodec = static_cast<AudioCodec>(r.u32v()); s.audioBitrateKbps = r.u32v(); s.audioSampleRate = r.u32v(); s.audioChannels = r.u32v();
    s.container = r.u32v(); s.outputColorSpace = static_cast<ColorSpace>(r.u32v()); s.toneMapToSdr = r.u32v() != 0;
    s.parallelSegments = r.u32v(); s.motionBlurSamples = r.u32v(); s.opticalFlowQuality = r.u32v(); s.scale = std::bit_cast<f32>(r.u32v());
    s.dither = r.u32v() != 0; s.aiUpscale = r.u32v(); s.trimToContent = r.u32v() != 0; s.quality = r.u32v(); s.safeMode = r.u32v();
    return s;
}
bool valid_settings(const ExportSettings& s) noexcept {
    // The platform APIs use width=0 (derive aspect ratio), height=0 (native
    // raster), fps=0 (composition rate). These are valid restart settings.
    return std::isfinite(s.fps) && s.fps >= 0 && std::isfinite(s.scale) && s.scale > 0 &&
        static_cast<u32>(s.videoCodec) <= static_cast<u32>(ExportCodec::HEVC) &&
        (s.aiUpscale == 0 || s.aiUpscale == 2 || s.aiUpscale == 4);
}
} // namespace

Status capture(const Project& project, CompositionId composition, const ExportSettings& settings,
               const PathResolver& resolve, std::unique_ptr<Project>& frozen, Package& package,
               bool requirePersistentSources, const std::vector<u64>* retainedImages) noexcept {
    try {
        SaveOptions save; save.writeThumbnail = false;
        std::vector<u8> initial;
        if (const Status s = ProjectSerializer::encode(project, save, initial); !s.ok()) return s;
        return capture_snapshot(std::move(initial), composition, settings, resolve, frozen, package,
                                requirePersistentSources, retainedImages);
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; }
      catch (...) { return Errc::IoError; }
}

Status capture_snapshot(std::vector<u8> initial, CompositionId composition, const ExportSettings& settings,
               const PathResolver& resolve, std::unique_ptr<Project>& frozen, Package& package,
               bool requirePersistentSources, const std::vector<u64>* retainedImages) noexcept {
    try {
        Package candidate; candidate.settings = settings; candidate.composition = composition;
        SaveOptions save; save.writeThumbnail = false;
        if (initial.size() > kMaxProjectBytes)
            return Status{Errc::OutOfRange, "projeto excede o tamanho limite do snapshot de exportacao"};
        std::unique_ptr<Project> copy;
        if (const Status s = clone(initial, copy); !s.ok()) return s;
        initial.clear(); initial.shrink_to_fit();
        if (!copy->timeline().composition(composition)) return Errc::NotFound;
        copy->timeline().set_current(composition);
        // 0.2.4: so os assets que a composicao exportada alcanca (camadas,
        // aninhadas, texturas, HDRI, LUT). Um asset morto de clipe apagado ou
        // de midia substituida derrubava todo export com erro 18. Os demais
        // ficam no snapshot com o caminho intacto, sem passar pelo resolvedor.
        const auto reachable = copy->assets_reachable_from(composition);
        std::unordered_set<u64> reachableIds;
        reachableIds.reserve(reachable.size());
        for (const AssetId id : reachable) reachableIds.insert(id.pack());
        std::unordered_set<u64> retainedImageIds;
        if (retainedImages) retainedImageIds.insert(retainedImages->begin(), retainedImages->end());
        std::unordered_set<u64> compositions;
        std::vector<CompositionId> pendingComps{composition};
        while (!pendingComps.empty()) {
            const CompositionId id = pendingComps.back(); pendingComps.pop_back();
            if (!compositions.insert(id.pack()).second) continue;
            const Composition* comp = copy->timeline().composition(id);
            if (!comp) continue;
            comp->layers().for_each([&](LayerId, const Layer& l) {
                if (l.kind == LayerKind::Composition && l.nested.composition.valid()) pendingComps.push_back(l.nested.composition);
            });
        }
        PathIndex pathIndex;
        const auto trackPath = [&](std::string& path, bool allowUri = false) {
            return add_path(candidate, pathIndex, path, resolve, allowUri);
        };
        // Textura, mapa, fonte ou quadro usado por uma receita (forma, texto e PNG
        // 3D, terreno, sequencia): a mesma regra da midia, e o que nao resolve sai
        // como a previa mostra (sem a textura, com a fonte de reserva).
        const auto trackExtra = [&](std::string& path) -> Status {
            if (requirePersistentSources) return trackPath(path);
            const Status s = trackPath(path, true);
            return s.code() == Errc::MediaSourceMissing ? OkStatus : s;
        };
        Status status;
        copy->for_each_asset([&](AssetId id, Asset& asset) {
            if (!status.ok()) return;
            asset.proxyPath.clear(); // Final export always resolves the original.
            if (!reachableIds.contains(id.pack())) return;
            // Imagem com os pixels ja retidos pelo export: o render nao abre o
            // arquivo, entao uma URI que expirou nao precisa ser lida de novo.
            if (!requirePersistentSources && asset.kind == AssetKind::Image && retainedImageIds.contains(id.pack())) return;
            scene3d::Text3DSpec text;
            scene3d::Shape3DSpec shape;
            scene3d::Image3DSpec image3d;
            ImageSequenceSpec sequence;
            if (decode_image_sequence(asset.sourcePath, sequence)) {
                // Sequência de imagens: cada quadro presente é uma dependência,
                // e a receita congelada aponta para a pasta já resolvida.
                std::string folder;
                for (i64 n : sequence.present_numbers()) {
                    std::string path = sequence.directory + "/" + sequence.file_name(n);
                    status = trackExtra(path);
                    if (!status.ok()) return;
                    if (folder.empty()) folder = utf8(std::filesystem::u8path(path).parent_path());
                }
                if (!folder.empty()) sequence.directory = folder;
                asset.sourcePath = encode_image_sequence(sequence);
            } else if (scene3d::decode_text3d(asset.sourcePath, text)) {
                if (const auto font = scene3d::text3d_font(text)) {
                    text.fontPath = font->source_path();
                    TextData data; data.content = text.content;
                    for (auto path : aurea::text::source_dependencies(*font, data)) {
                        status = trackExtra(path); if (!status.ok()) return;
                    }
                    status = trackExtra(text.fontPath);
                }
                // Fonte nao resolvida: o render usa a de reserva (como na previa);
                // antes isto derrubava o export inteiro com "midia nao pode ser lida".
                if (status.ok()) status = trackExtra(text.texturePath);
                asset.sourcePath = scene3d::encode_text3d(text);
            } else if (scene3d::decode_shape3d(asset.sourcePath, shape)) {
                scene3d::visit_shape3d_images(shape, [&](std::string& path) { if (status.ok()) status = trackExtra(path); });
                asset.sourcePath = scene3d::encode_shape3d(shape);
            } else if (scene3d::decode_image3d(asset.sourcePath, image3d)) {
                status = trackExtra(image3d.imagePath);
                asset.sourcePath = scene3d::encode_image3d(image3d);
            } else if (scene3d::TerrainSpec terrain; scene3d::decode_terrain(asset.sourcePath, terrain)) {
                scene3d::visit_terrain_paths(terrain, [&](std::string& path) { if (status.ok() && !path.empty()) status = trackExtra(path); });
                asset.sourcePath = scene3d::encode_terrain(terrain);
            } else if (!asset.sourcePath.empty()) {
                status = trackPath(asset.sourcePath, !requirePersistentSources);
                if (status.ok() && requirePersistentSources && asset.kind == AssetKind::Model3D)
                    status = add_gltf_dependencies(candidate, pathIndex, asset.sourcePath);
            } else if (requirePersistentSources && (asset.kind == AssetKind::Image || asset.kind == AssetKind::Video || asset.kind == AssetKind::Audio || asset.kind == AssetKind::Model3D)) {
                status = Status{Errc::NotSupported, "fonte apenas em memoria nao pode ser recuperada apos fechar o app"};
            }
        });
        if (!status.ok()) return status;
        copy->timeline().for_each_composition([&](CompositionId compId, Composition& comp) {
            if (!compositions.contains(compId.pack())) return;
            comp.layers().for_each([&](LayerId, Layer& layer) {
                if (!status.ok() || layer.kind != LayerKind::Text) return;
                if (const auto font = text::FontManager::instance().font_for(layer.text)) {
                    layer.text.fontPath = font->source_path();
                    for (auto path : text::source_dependencies(*font, layer.text)) {
                        status = trackExtra(path); if (!status.ok()) return;
                    }
                    status = trackExtra(layer.text.fontPath);
                }   // sem fonte resolvida: a de reserva, igual a previa
            });
        });
        if (!status.ok()) return status;
        if (const Status s = ProjectSerializer::encode(*copy, save, candidate.projectBytes); !s.ok()) return s;
        if (candidate.projectBytes.size() > kMaxProjectBytes)
            return Status{Errc::OutOfRange, "projeto preparado excede o tamanho limite do snapshot de exportacao"};
        frozen = std::move(copy); package = std::move(candidate);
        return OkStatus;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; }
      catch (...) { return Errc::IoError; }
}
Status fingerprint_sources(Package& package, const std::atomic<bool>* cancel,
                           const FingerprintProgress* progress) noexcept {
    try {
        auto dependencies = package.dependencies;
        if (progress && progress->bytesTotal) {
            // O total vem antes do primeiro byte: a tela mostra a fração desde já.
            u64 total = 0;
            for (const auto& d : dependencies) {
                std::error_code ec;
                const auto bytes = std::filesystem::file_size(std::filesystem::u8path(d.path), ec);
                if (!ec) total += static_cast<u64>(bytes);
            }
            progress->bytesTotal->store(total, std::memory_order_relaxed);
        }
        for (auto& d : dependencies) {
            if (cancel && cancel->load(std::memory_order_acquire)) return Errc::Cancelled;
            if (const Status s = fingerprint(d.path, d, cancel, progress); !s.ok()) return s;
        }
        package.dependencies = std::move(dependencies); return OkStatus;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; } catch (...) { return Errc::IoError; }
}
Status validate_sources(const Package& package) noexcept {
    try {
        for (const auto& d : package.dependencies) {
            Dependency actual;
            if (const Status s = fingerprint(d.path, actual); !s.ok()) return s;
            if (d.bytes != actual.bytes || d.contentHash != actual.contentHash)
                return Status{Errc::ChecksumMismatch, "fonte de export alterada desde o snapshot"};
        }
        return OkStatus;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; } catch (...) { return Errc::IoError; }
}
Status write(const std::string& path, const Package& package) noexcept {
    try {
        if (!valid_settings(package.settings) || package.projectBytes.empty() || package.projectBytes.size() > kMaxProjectBytes ||
            package.dependencies.size() > kMaxDependencies || package.outputPath.size() > kMaxPathBytes) return Errc::InvalidArgument;
        Writer payload;
        payload.u32v(static_cast<u32>(package.state)); payload.u32v(static_cast<u32>(package.result));
        payload.u32v(package.acceptedFrames); payload.u64v(package.composition.pack());
        settings_write(payload, package.settings); payload.string(package.outputPath);
        payload.u32v(static_cast<u32>(package.dependencies.size()));
        for (const auto& d : package.dependencies) {
            if (d.path.size() > kMaxPathBytes) return Errc::InvalidArgument;
            payload.string(d.path); payload.u64v(d.bytes); payload.u64v(d.contentHash);
            if (payload.bytes.size() > (4ull << 20))
                return Status{Errc::OutOfRange, "indice de fontes excede o tamanho limite do pacote de recuperacao"};
        }
        payload.u64v(package.projectBytes.size());
        payload.bytes.insert(payload.bytes.end(), package.projectBytes.begin(), package.projectBytes.end());
        if (payload.bytes.size() + 24 > kMaxPackageBytes)
            return Status{Errc::OutOfRange, "pacote de recuperacao excede o tamanho limite"};
        Writer file; file.bytes.reserve(payload.bytes.size() + 24);
        file.u32v(kMagic); file.u32v(kVersion); file.u64v(payload.bytes.size()); file.u64v(hash_bytes(payload.bytes.data(), payload.bytes.size()));
        file.bytes.insert(file.bytes.end(), payload.bytes.begin(), payload.bytes.end());
        return fileio::write_atomic(path, file.bytes.data(), file.bytes.size(), {true, false});
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; } catch (...) { return Errc::IoError; }
}
Status read(const std::string& path, Package& package, std::unique_ptr<Project>& frozen) noexcept {
    try {
        std::vector<u8> bytes;
        if (!fileio::read_all(path, bytes, kMaxPackageBytes)) return fileio::exists(path) ? Errc::CorruptData : Errc::NotFound;
        Reader header{bytes.data(), bytes.size()};
        if (header.u32v() != kMagic) return Errc::UnsupportedFormat;
        if (header.u32v() != kVersion) return Errc::UnsupportedVersion;
        const u64 size = header.u64v(), expected = header.u64v();
        if (!header.ok || size != bytes.size() - header.at) return Errc::CorruptData;
        if (hash_bytes(bytes.data() + header.at, static_cast<usize>(size)) != expected) return Errc::ChecksumMismatch;
        Reader r{bytes.data() + header.at, static_cast<usize>(size)};
        Package candidate;
        candidate.state = static_cast<State>(r.u32v()); candidate.result = static_cast<Errc>(r.u32v());
        candidate.acceptedFrames = r.u32v(); candidate.composition = CompositionId::unpack(r.u64v());
        candidate.settings = settings_read(r); candidate.outputPath = r.string();
        const u32 count = r.u32v();
        if (!r.ok || count > kMaxDependencies || !valid_settings(candidate.settings) ||
            static_cast<u32>(candidate.state) > 2 || static_cast<u32>(candidate.result) > static_cast<u32>(Errc::EncoderUnavailable)) return Errc::CorruptData;
        candidate.dependencies.reserve(count);
        std::unordered_set<std::string> seen;
        for (u32 i = 0; i < count; ++i) {
            Dependency d; d.path = r.string(); d.bytes = r.u64v(); d.contentHash = r.u64v();
            if (!r.ok || d.path.empty() || unsupported_uri(d.path) || !std::filesystem::u8path(d.path).is_absolute() || !seen.insert(d.path).second) return Errc::CorruptData;
            candidate.dependencies.push_back(std::move(d));
        }
        const u64 projectSize = r.u64v();
        if (!r.ok || projectSize == 0 || projectSize > kMaxProjectBytes || projectSize != r.n - r.at) return Errc::CorruptData;
        candidate.projectBytes.assign(r.p + r.at, r.p + r.n);
        std::unique_ptr<Project> copy;
        if (const Status s = clone(candidate.projectBytes, copy); !s.ok()) return s;
        if (!copy->timeline().composition(candidate.composition)) return Errc::ProjectCorrupted;
        if (const Status s = validate_sources(candidate); !s.ok()) return s;
        copy->timeline().set_current(candidate.composition);
        package = std::move(candidate); frozen = std::move(copy); return OkStatus;
    } catch (const std::bad_alloc&) { return Errc::OutOfMemory; } catch (...) { return Errc::CorruptData; }
}
Status write_project(const std::string& path, const Package& package) noexcept {
    return fileio::write_atomic(path, package.projectBytes.data(), package.projectBytes.size(), {true, false});
}

Result<u32> cleanup_temporary_outputs(const std::string& directory, const std::string& currentOutput,
                                     const std::atomic<bool>* cancel) noexcept {
    try {
        if (directory.empty()) return u32{0};
        namespace fs = std::filesystem;
        std::error_code ec;
        const fs::path requested = fs::u8path(directory);
        const auto status = fs::symlink_status(requested, ec);
        if (ec || !fs::exists(status)) return u32{0};
        if (!fs::is_directory(status) || fs::is_symlink(status)) {
            AUREA_LOG_WARN("export cleanup: root status rejected requested=%s type=%d directory=%d symlink=%d",
                directory.c_str(), static_cast<int>(status.type()), fs::is_directory(status), fs::is_symlink(status));
            return Status{Errc::InvalidArgument};
        }
        const fs::path root = fs::canonical(requested, ec);
        if (ec || root.empty() || root == root.root_path()) {
            AUREA_LOG_WARN("export cleanup: canonical root rejected requested=%s root=%s error=%d",
                directory.c_str(), utf8(root).c_str(), ec.value());
            return Status{Errc::InvalidArgument};
        }
        const fs::path absoluteRoot = fs::absolute(requested, ec).lexically_normal();
        if (ec || root != absoluteRoot) {
            AUREA_LOG_WARN("export cleanup: redirected root rejected requested=%s canonical=%s absolute=%s error=%d",
                directory.c_str(), utf8(root).c_str(), utf8(absoluteRoot).c_str(), ec.value());
            return Status{Errc::InvalidArgument}; // Reject redirected ancestors/junctions too.
        }
        const fs::path output = fs::weakly_canonical(fs::u8path(currentOutput), ec);
        if (ec) return Status{Errc::IoError};
        const auto pid =
#if defined(_WIN32)
            _getpid();
#else
            getpid();
#endif
        const std::string liveStaging = ".aurea-startup-" + std::to_string(pid) + "-";
        u32 removed = 0;
        for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
            if (cancel && cancel->load(std::memory_order_acquire)) return Status{Errc::Cancelled};
            const fs::path candidate = it->path();
            const auto entryStatus = it->symlink_status(ec);
            if (ec) break;
            if (!fs::is_regular_file(entryStatus) || fs::is_symlink(entryStatus)) continue;
            const fs::path real = fs::canonical(candidate, ec);
            if (ec) break;
            if (real.parent_path() != root || real == output) continue;
            const std::string name = utf8(candidate.filename());
            if (name.find(liveStaging) != std::string::npos) continue;
            std::string ext = utf8(candidate.extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".mp4" && ext != ".png" && ext != ".gif" && ext != ".zip") continue;
            // A recovery package holds an immutable project/source manifest.
            // Keep both it and its output companion, even when the MP4 failed.
            if (fs::exists(fs::u8path(utf8(candidate) + ".aurea-export"), ec)) continue;
            if (ec) break;
            if (fs::remove(candidate, ec)) ++removed;
            if (ec) break;
        }
        if (ec) return Status{Errc::IoError};
        return removed;
    } catch (const std::bad_alloc&) { return Status{Errc::OutOfMemory}; }
      catch (...) { return Status{Errc::IoError}; }
}
} // namespace aurea::export_recovery
