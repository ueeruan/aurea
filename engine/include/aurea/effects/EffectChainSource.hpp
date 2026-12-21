// =============================================================================
//  Aurea / effects / EffectChainSource.hpp
//
//  A camada ANTES da pilha de efeitos (1.2.5, "Compor com o original"): a
//  entrada do primeiro efeito, já com as máscaras, na região e densidade em que
//  a cadeia começou. É a MESMA textura do grafo que entrou na cadeia — nenhuma
//  cópia, nenhum passe: o FrameGraph só estende a vida dela até o último passe
//  que a lê. Sem efeito que leia, nada muda no quadro.
//
//  Vale durante `EffectGraph::build` (no `build` de cada efeito, para o MESMO
//  contexto): na imagem do passado (Detectar movimento) e nos vizinhos no tempo
//  (Aprimorar) é a fonte DELES. Fora disso (efeito montado direto, prévia do
//  catálogo, transição de corte) devolve nulo e o efeito usa a própria entrada.
//
//  Fica fora de `EffectBuildContext` de propósito: mudar o layout da classe
//  recompila ~370 objetos do motor e, com vários builds em paralelo, mistura
//  objetos de layouts diferentes. Quando der, vira membro do contexto.
// =============================================================================
#pragma once

#include "aurea/effects/Effect.hpp"

namespace aurea {

/// A imagem da camada antes dos efeitos, ou nulo fora da cadeia deste `ctx`.
[[nodiscard]] const LayerImage* effect_chain_source(const EffectBuildContext& ctx) noexcept;

} // namespace aurea
