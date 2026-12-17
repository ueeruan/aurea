#pragma once
// =============================================================================
//  Aurea / ai / TinyNet.hpp
//
//  Executor pequeno de redes em CPU para o Aurea Live2D: rosto (detector,
//  478 pontos, 52 expressões) e partes da pessoa, todas do MediaPipe (Google,
//  Apache-2.0) empacotadas por tools/character/pack_nets.py.
//
//  Por que não o ncnn: estas redes são NHWC e usam reshape em lote, resize e
//  pad que teriam de ser reescritos um a um; aqui o grafo é o original e a
//  conta é a mesma em Android, iOS e PC (o resultado não depende da GPU).
// =============================================================================
#include "aurea/core/Types.hpp"

#include <atomic>
#include <string>
#include <vector>

namespace aurea::ai {

class TinyNet {
public:
    /// `data` (um .tnet) fica com quem chama e precisa viver até o fim do
    /// `load`: os pesos são expandidos para f32 aqui dentro.
    [[nodiscard]] bool load(const u8* data, usize size);
    [[nodiscard]] bool loaded() const noexcept { return !ops_.empty(); }
    void clear() noexcept;

    /// Forma (NHWC) da entrada `i` / da saída `i`.
    [[nodiscard]] const i32* input_shape(u32 i = 0) const noexcept { return tensors_[inputs_[i]].dim; }
    [[nodiscard]] u32 outputs() const noexcept { return static_cast<u32>(outputs_.size()); }
    [[nodiscard]] const std::vector<f32>& output(u32 i) const noexcept { return tensors_[outputs_[i]].value; }

    /// `input` = a primeira entrada inteira. `threads` inclui a que chama.
    /// false = não carregada ou cancelada.
    [[nodiscard]] bool run(const f32* input, u32 threads = 1, const std::atomic<bool>* cancel = nullptr);

private:
    struct Tensor {
        i32 dim[4]{1, 1, 1, 1};
        bool constant = false;
        i32 lastUse = -1;
        std::vector<f32> value;
        [[nodiscard]] usize count() const noexcept {
            return static_cast<usize>(dim[0]) * static_cast<usize>(dim[1]) * static_cast<usize>(dim[2]) * static_cast<usize>(dim[3]);
        }
    };
    struct Op {
        i32 code, act, pad, sx, sy, n, in[3], out, p[4], reserved[2];
    };
    void step(const Op& op, u32 threads);
    /// Memória reaproveitada entre as contas e entre as execuções.
    void obtain(std::vector<f32>& v, usize n);
    void recycle(std::vector<f32>& v);
    /// Entrada com a borda de zeros que o kernel pede (a própria entrada quando
    /// não precisa). `stride` = floats por linha.
    [[nodiscard]] const f32* padded(const Op& op, const Tensor& a, const Tensor& w, const Tensor& out, i32& stride);

    std::vector<Tensor> tensors_;
    std::vector<Op> ops_;
    std::vector<i32> inputs_, outputs_;
    std::vector<std::vector<f32>> pool_;
    std::vector<f32> pad_;
};

} // namespace aurea::ai
