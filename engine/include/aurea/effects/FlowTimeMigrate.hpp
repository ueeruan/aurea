#pragma once
// =============================================================================
//  1.2.0 — Flow Retime / Flow Motion Blur (fora do catálogo) viram Retime
//  óptico / Motion Blur por vetores ao abrir, colar ou importar uma camada.
//  Regras em src/effects/builtin/FlowTimeMigrate.cpp.
// =============================================================================

namespace aurea {

struct Layer;

/// Converte NO LUGAR os efeitos antigos da camada (mesmo id e posição; os
/// parâmetros e as trilhas vão para os equivalentes). Verdadeiro se mudou algo.
bool migrate_flow_time_effects(Layer& layer);

} // namespace aurea
