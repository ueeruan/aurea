#pragma once
// Captura do motor num PC ocupado: o prazo dela (4 s sem andar, 30 s no total) é do produto e vale
// para o aparelho. Num teste que mede PIXELS, só o prazo esgotado se repete; todo outro erro volta igual.
#include "aurea/core/Result.hpp"
#include <cstdio>

namespace aurea::test {
template <class Capture>
Status retry_capture(Capture&& capture) {
    Status status = OkStatus;
    for (int attempt = 0; attempt < 4; ++attempt) {
        status = capture();
        if (status.code() != Errc::Timeout) break;
        std::printf("\n    captura: prazo esgotado, tentativa %d", attempt + 1);
    }
    return status;
}
} // namespace aurea::test
