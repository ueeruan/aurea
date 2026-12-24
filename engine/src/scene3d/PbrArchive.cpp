// 1.2.0 (F7): pacote de material PBR em ZIP. Ver PbrArchive.hpp.

#include "aurea/scene3d/PbrArchive.hpp"

#include "aurea/export/ImageEncode.hpp"
#include "aurea/project/FileIO.hpp"
#include "aurea/project/ProjectPackage.hpp"

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "stb_image.h"   // a implementação mora no GltfImporter.cpp
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <memory>
#include <new>

namespace aurea::scene3d {

namespace {

namespace fs = std::filesystem;

/// path → std::string UTF-8 (em C++20 `u8string()` devolve `std::u8string`).
std::string utf8_path(const fs::path& p) {
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

struct Token {
    std::string text;   ///< minúsculo
    usize begin = 0;    ///< posição no nome original (sem extensão)
};

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view file_name(std::string_view path) {
    const usize slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string_view stem(std::string_view name) {
    const usize dot = name.find_last_of('.');
    return dot == std::string_view::npos || dot == 0 ? name : name.substr(0, dot);
}

std::string_view extension(std::string_view name) {
    const usize dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
}

/// "Rock_BaseColor-2K" → rock · basecolor · 2k (separadores e troca minúscula→Maiúscula).
std::vector<Token> tokens(std::string_view s) {
    std::vector<Token> out;
    usize i = 0;
    while (i < s.size()) {
        while (i < s.size() && !std::isalnum(static_cast<unsigned char>(s[i]))) ++i;
        if (i >= s.size()) break;
        const usize start = i;
        ++i;
        while (i < s.size() && std::isalnum(static_cast<unsigned char>(s[i]))) {
            const bool upperAfterLower = std::isupper(static_cast<unsigned char>(s[i])) && std::islower(static_cast<unsigned char>(s[i - 1]));
            if (upperAfterLower) break;
            ++i;
        }
        out.push_back({lower(s.substr(start, i - start)), start});
    }
    return out;
}

PbrMap token_map(const std::string& t) {
    static const std::map<std::string, PbrMap> kTable = {
        {"albedo", PbrMap::Albedo}, {"basecolor", PbrMap::Albedo}, {"basecolour", PbrMap::Albedo}, {"diffuse", PbrMap::Albedo},
        {"diff", PbrMap::Albedo}, {"color", PbrMap::Albedo}, {"colour", PbrMap::Albedo}, {"col", PbrMap::Albedo}, {"alb", PbrMap::Albedo},
        {"normal", PbrMap::Normal}, {"nor", PbrMap::Normal}, {"nrm", PbrMap::Normal}, {"norm", PbrMap::Normal},
        {"normalgl", PbrMap::Normal}, {"normaldx", PbrMap::Normal}, {"normalmap", PbrMap::Normal}, {"nmap", PbrMap::Normal},
        {"roughness", PbrMap::Roughness}, {"rough", PbrMap::Roughness}, {"rgh", PbrMap::Roughness},
        {"metallic", PbrMap::Metallic}, {"metalness", PbrMap::Metallic}, {"metal", PbrMap::Metallic}, {"met", PbrMap::Metallic},
        {"ao", PbrMap::Ao}, {"ambientocclusion", PbrMap::Ao}, {"occlusion", PbrMap::Ao}, {"occ", PbrMap::Ao},
        {"height", PbrMap::Height}, {"heightmap", PbrMap::Height}, {"disp", PbrMap::Height}, {"displacement", PbrMap::Height},
        {"displace", PbrMap::Height}, {"bump", PbrMap::Height},
        {"emissive", PbrMap::Emissive}, {"emission", PbrMap::Emissive}, {"emit", PbrMap::Emissive},
        {"opacity", PbrMap::Opacity}, {"alpha", PbrMap::Opacity}, {"transparency", PbrMap::Opacity}, {"opac", PbrMap::Opacity},
        {"orm", PbrMap::Orm}, {"arm", PbrMap::Orm}, {"occlusionroughnessmetallic", PbrMap::Orm},
    };
    const auto it = kTable.find(t);
    return it == kTable.end() ? PbrMap::Unknown : it->second;
}

/// Índice do token do mapa (o ÚLTIMO que casa: "Metal_Plate_BaseColor" é cor) e o mapa.
std::pair<i64, PbrMap> last_map_token(const std::vector<Token>& tk) {
    for (i64 i = static_cast<i64>(tk.size()) - 1; i >= 0; --i) {
        // "base" + "color" separados ("Base_Color").
        if (tk[static_cast<usize>(i)].text == "color" && i > 0 && tk[static_cast<usize>(i) - 1].text == "base")
            return {i - 1, PbrMap::Albedo};
        if (tk[static_cast<usize>(i)].text == "occlusion" && i > 0 && tk[static_cast<usize>(i) - 1].text == "ambient")
            return {i - 1, PbrMap::Ao};
        const PbrMap m = token_map(tk[static_cast<usize>(i)].text);
        if (m != PbrMap::Unknown) return {i, m};
    }
    return {-1, PbrMap::Unknown};
}

std::string trim_separators(std::string s) {
    auto sep = [](char c) { return !std::isalnum(static_cast<unsigned char>(c)); };
    while (!s.empty() && sep(s.back())) s.pop_back();
    usize b = 0;
    while (b < s.size() && sep(s[b])) ++b;
    return s.substr(b);
}

std::string parent_name(const std::string& path) {
    const fs::path p = fs::u8path(path).parent_path();
    const std::string n = utf8_path(p.filename());
    return n.empty() ? std::string("Material") : n;
}

} // namespace

const char* pbr_map_name(PbrMap m) noexcept {
    switch (m) {
    case PbrMap::Albedo: return "albedo";
    case PbrMap::Normal: return "normal";
    case PbrMap::Roughness: return "roughness";
    case PbrMap::Metallic: return "metallic";
    case PbrMap::Ao: return "ao";
    case PbrMap::Height: return "height";
    case PbrMap::Emissive: return "emissive";
    case PbrMap::Opacity: return "opacity";
    case PbrMap::Orm: return "orm";
    default: return "unknown";
    }
}

bool is_pbr_image(std::string_view fileName) noexcept {
    const std::string ext = lower(extension(file_name(fileName)));
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "tga" || ext == "bmp" || ext == "exr" || ext == "psd";
}

PbrMap classify_pbr_map(std::string_view fileName, bool* directX) noexcept {
    const std::vector<Token> tk = tokens(stem(file_name(fileName)));
    bool dx = false;
    for (const Token& t : tk)
        if (t.text == "dx" || t.text == "directx" || t.text == "normaldx") dx = true;
    if (directX) *directX = dx;
    return last_map_token(tk).second;
}

void group_pbr_files(const std::vector<std::string>& files, std::vector<PbrMaterialFiles>& out) {
    out.clear();
    std::vector<std::string> sorted;
    for (const std::string& f : files)
        if (is_pbr_image(f)) sorted.push_back(f);
    std::sort(sorted.begin(), sorted.end());
    std::map<std::string, usize> byKey;   // pasta + nome (minúsculo) → índice em out
    std::vector<std::pair<std::string, std::string>> unknown;   // pasta → arquivo
    for (const std::string& f : sorted) {
        const std::string_view base = stem(file_name(f));
        const std::vector<Token> tk = tokens(base);
        const auto [index, map] = last_map_token(tk);
        const std::string dir = utf8_path(fs::u8path(f).parent_path());
        if (map == PbrMap::Unknown) { unknown.emplace_back(dir, f); continue; }
        std::string name = trim_separators(std::string(base.substr(0, tk[static_cast<usize>(index)].begin)));
        if (name.empty()) name = parent_name(f);
        const std::string key = dir + "\n" + lower(name);
        auto it = byKey.find(key);
        if (it == byKey.end()) {
            it = byKey.emplace(key, out.size()).first;
            PbrMaterialFiles m;
            m.name = name;
            out.push_back(std::move(m));
        }
        PbrMaterialFiles& m = out[it->second];
        std::string& slot = m.maps[static_cast<usize>(map)];
        // Duas versões do mesmo mapa (normal GL e DX): fica a OpenGL, que é o padrão do Aurea.
        bool dx = false;
        (void)classify_pbr_map(f, &dx);
        if (map == PbrMap::Normal) {
            if (slot.empty() || (!dx && m.normalDirectX)) { slot = f; m.normalDirectX = dx; }
        } else if (slot.empty() || lower(extension(f)) == "exr") {
            slot = f;   // EXR (float) ganha do 8 bits no mesmo mapa (altura sem degraus)
        }
    }
    // Imagem sem mapa reconhecido: vai para o material da mesma pasta (o único, ou o primeiro).
    for (const auto& [dir, f] : unknown) {
        PbrMaterialFiles* target = nullptr;
        for (const auto& [key, i] : byKey)
            if (key.rfind(dir + "\n", 0) == 0) { target = &out[i]; break; }
        if (!target) {
            if (out.empty()) { PbrMaterialFiles m; m.name = parent_name(f); out.push_back(std::move(m)); }
            target = &out.front();
        }
        target->unknown.push_back(f);
    }
}

Status import_pbr_archive(const std::string& zipPath, const std::string& outDir,
                          std::vector<PbrMaterialFiles>& out) noexcept {
    out.clear();
    std::vector<std::string> files;
    if (const Status s = package::extract_model_archive(zipPath, outDir, files); !s.ok()) return s;
    // ZIP dentro de ZIP (pacotes de site trazem "2K.zip", "4K.zip"...): até 3 níveis.
    std::vector<std::string> all;
    std::vector<std::pair<std::string, int>> pending;
    for (std::string& f : files) {
        if (!fs::u8path(f).is_absolute()) f = utf8_path(fs::u8path(outDir) / fs::u8path(f));
        pending.emplace_back(f, 1);
    }
    u32 nested = 0;
    while (!pending.empty()) {
        auto [f, depth] = pending.back();
        pending.pop_back();
        if (lower(extension(file_name(f))) == "zip" && depth <= 3 && nested < 32) {
            const std::string inner = f + ".d";
            std::vector<std::string> innerFiles;
            if (package::extract_model_archive(f, inner, innerFiles).ok()) {
                ++nested;
                for (std::string& g : innerFiles) {
                    if (!fs::u8path(g).is_absolute()) g = utf8_path(fs::u8path(inner) / fs::u8path(g));
                    pending.emplace_back(g, depth + 1);
                }
            }
            continue;
        }
        all.push_back(f);
    }
    group_pbr_files(all, out);
    if (out.empty()) return Status{Errc::NotFound, "nenhuma imagem de material no pacote"};
    for (PbrMaterialFiles& m : out)
        if (!m.maps[static_cast<usize>(PbrMap::Orm)].empty()) (void)split_pbr_orm(m);
    return OkStatus;
}

Status split_pbr_orm(PbrMaterialFiles& m) noexcept try {
    const std::string& orm = m.maps[static_cast<usize>(PbrMap::Orm)];
    if (orm.empty()) return Status{Errc::InvalidArgument};
    std::vector<u8> file;
    if (!fileio::read_all(orm, file, 256u << 20)) return Status{Errc::IoError, "ORM ilegivel"};
    int w = 0, h = 0, comp = 0;
    // O tamanho sai do cabeçalho: um ORM de 16K era decodificado inteiro (1 GB) só para ser recusado.
    if (!stbi_info_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &comp) || w <= 0 || h <= 0 ||
        static_cast<u64>(w) * static_cast<u64>(h) > 8192ull * 8192ull)
        return Status{Errc::UnsupportedFormat, "ORM"};
    const std::unique_ptr<stbi_uc, void (*)(void*)> px(
        stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &comp, 4), stbi_image_free);
    if (!px || w <= 0 || h <= 0) return Status{Errc::UnsupportedFormat, "ORM"};
    std::vector<u8>().swap(file);
    const usize n = static_cast<usize>(w) * static_cast<usize>(h);
    const std::string base = utf8_path(fs::u8path(orm).parent_path() / fs::u8path(std::string(stem(file_name(orm)))));
    const PbrMap targets[3] = {PbrMap::Ao, PbrMap::Roughness, PbrMap::Metallic};
    Status result = OkStatus;
    std::vector<u8> gray(n * 4);
    for (usize c = 0; c < 3; ++c) {
        std::string& slot = m.maps[static_cast<usize>(targets[c])];
        if (!slot.empty()) continue;   // o pacote já trouxe o mapa separado
        for (usize i = 0; i < n; ++i) {
            const u8 v = px.get()[i * 4 + c];
            gray[i * 4] = gray[i * 4 + 1] = gray[i * 4 + 2] = v;
            gray[i * 4 + 3] = 255;
        }
        std::vector<u8> png;
        if (const Status s = encode_png(gray.data(), static_cast<u32>(w), static_cast<u32>(h), false, png); !s.ok()) { result = s; continue; }
        const std::string path = base + "_" + pbr_map_name(targets[c]) + ".png";
        if (const Status s = fileio::write_atomic(path, png.data(), png.size()); !s.ok()) { result = s; continue; }
        slot = path;
    }
    return result;
} catch (const std::bad_alloc&) {
    // ORM de 8K pede ~700 MB no pico: sem memória o material fica sem estes mapas.
    return Status{Errc::OutOfMemory, "ORM"};
}

} // namespace aurea::scene3d
