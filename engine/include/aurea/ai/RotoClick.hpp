#pragma once

// =============================================================================
//  Aurea / ai / RotoClick.hpp
//
//  Seleção por clique do Roto: a pessoa toca no objeto e a rede devolve o
//  recorte daquele quadro (EfficientTAM-Ti 512). No rastreamento temporal, o
//  encoder e a atenção de memória reavaliam o objeto em intervalos da cadeia.
//  As redes sobem em worker, com orçamento para as ativações da CPU e quatro
//  referências de memória. Os dispositivos Vulkan elegíveis podem usar a GPU.
// =============================================================================

#include "aurea/core/Types.hpp"

#include <array>
#include <mutex>
#include <span>
#include <vector>

namespace aurea::ai {

class RotoClick {
public:
    /// O lado da entrada da rede: o quadro inteiro vira um quadrado, como no treino.
    static constexpr u32 kInput = 512;
    /// Cliques por quadro que entram na rede (os últimos).
    static constexpr u32 kMaxPoints = 16;

    struct Point {
        f32 x = 0.0f, y = 0.0f;   ///< 0..1 do quadro
        bool positive = true;     ///< objeto (true) ou fundo (false)
    };

    /// `rgb` = kInput² × 3. `imageKey` identifica o quadro: repetido, o encoder
    /// não roda de novo. Saída size², 0..1. false = sem objeto, sem memória ou
    /// sem o modelo neste build: quem chama fica com o caminho dos traços.
    [[nodiscard]] bool run(u64 imageKey, const u8* rgb, const Point* points, u32 count, u32 size, std::vector<f32>& out, bool preferGpu = false);
    static constexpr u32 kMemoryFrames = 4;
    using ReadMemoryFrame = bool (*)(void*, i64, std::vector<u8>&, std::vector<f32>&);
    // Buffer de quatro quadros. A referência mais antiga continua sendo a base.
    [[nodiscard]] bool track(const u8* rgb, u32 size, u64 identity, std::span<const i64> frames,
                             ReadMemoryFrame read, void* user, std::vector<f32>& out, bool preferGpu);
    /// Solta o resultado do encoder (pressão de memória). Não espera a rede.
    void clear() noexcept;

private:
    [[nodiscard]] bool encode(const u8* rgb, bool gpu);
    bool remember(u64 identity, i64 frame, u32 size, bool gpu, ReadMemoryFrame read, void* user);
    struct Memory {
        u64 identity = 0, stamp = 0;
        i64 frame = 0;
        std::vector<f32> tokens;
        std::array<f32, 256> object{};
        bool hasObject = false;
    };
    std::array<Memory, kMemoryFrames> memory_;
    u64 stamp_ = 0;
    [[nodiscard]] bool decode(const Point* points, u32 count, u32 size, std::vector<f32>& out, bool gpu, std::array<f32, 256>* objectPointer = nullptr);

    std::mutex mutex_;
    u64 featuresKey_ = 0;
    std::vector<f32> features_;   ///< 256 × 32 × 32
};

} // namespace aurea::ai
