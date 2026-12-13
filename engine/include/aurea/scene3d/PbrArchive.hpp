#pragma once
// 1.2.0 (F7): pacote de material PBR em ZIP, do jeito que vem do site.
//
// O pacote é extraído (inclusive ZIP dentro de ZIP) e cada imagem é reconhecida
// pelo NOME do arquivo — sem renomear nada: albedo/basecolor/diff/color, normal
// (nor_gl/nor_dx/normal_opengl/normal_directx...), roughness/rough, metallic/
// metalness, ao/occlusion, height/disp/displacement, emissive/emission,
// opacity/alpha e os empacotados ORM/ARM (oclusão, rugosidade, metal em R, G, B).
// Vários materiais no mesmo pacote viram vários `PbrMaterialFiles` (agrupados
// pelo nome sem a parte do mapa e da resolução). O que não foi reconhecido vai
// em `unknown`, para a pessoa corrigir na tela.

#include "aurea/core/Result.hpp"
#include "aurea/core/Types.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace aurea::scene3d {

enum class PbrMap : u8 { Albedo = 0, Normal, Roughness, Metallic, Ao, Height, Emissive, Opacity, Orm, Unknown };
inline constexpr usize kPbrMapCount = 9;   ///< sem o Unknown

/// Nome estável do mapa (ponte e telas): "albedo", "normal", "roughness", ...
[[nodiscard]] const char* pbr_map_name(PbrMap m) noexcept;

struct PbrMaterialFiles {
    std::string name;                               ///< nome do material (parte comum dos arquivos)
    std::array<std::string, kPbrMapCount> maps{};   ///< caminho por PbrMap (vazio = não veio)
    /// Normal no padrão DirectX (verde invertido): veio no nome (nor_dx, directx).
    /// A tela oferece trocar; o padrão do Aurea é OpenGL.
    bool normalDirectX = false;
    std::vector<std::string> unknown;               ///< imagens que não deu para reconhecer
};

/// O mapa pelo nome do arquivo (com ou sem pasta e extensão). `directX` recebe
/// true quando o nome diz DirectX (dx/directx) e false quando diz OpenGL ou nada.
[[nodiscard]] PbrMap classify_pbr_map(std::string_view fileName, bool* directX = nullptr) noexcept;

/// A imagem é de um formato que o Aurea lê como mapa (png, jpg, tga, bmp, exr...).
[[nodiscard]] bool is_pbr_image(std::string_view fileName) noexcept;

/// Agrupa arquivos (já extraídos) em materiais; ordem estável por nome.
void group_pbr_files(const std::vector<std::string>& files, std::vector<PbrMaterialFiles>& out);

/// Extrai `zipPath` numa pasta NOVA `outDir` (ZIPs de dentro também, até 3 níveis)
/// e agrupa as imagens. Sem nenhuma imagem reconhecível: NotFound.
[[nodiscard]] Status import_pbr_archive(const std::string& zipPath, const std::string& outDir,
                                        std::vector<PbrMaterialFiles>& out) noexcept;

/// ORM/ARM → três PNGs ao lado do arquivo (…_ao.png, …_roughness.png, …_metallic.png)
/// e preenche Ao/Roughness/Metallic de `m` quando estiverem vazios.
[[nodiscard]] Status split_pbr_orm(PbrMaterialFiles& m) noexcept;

} // namespace aurea::scene3d
