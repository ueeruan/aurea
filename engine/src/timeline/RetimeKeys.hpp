#pragma once
// O que uma mudança de escala do tempo local tem de levar JUNTO com os
// keyframes e não mora neles: os pontos da curva livre (Track::freeEases) e as
// alças do caminho de posição (Layer::positionTangents), os dois guardados pelo
// instante do keyframe. Sem isto a chave andava e eles ficavam no instante
// antigo: o caminho curvo virava reta e a curva livre voltava à bézier.
#include "aurea/timeline/Layer.hpp"

#include <algorithm>
#include <vector>

namespace aurea::retime_keys {

/// `map`: tempo local antigo → novo, crescente (a mesma conta dos keyframes).
template <typename Map>
void free_eases(Track& t, const Map& map) {
    for (FreeEaseKey& e : t.freeEases) e.time = FrameIndex{map(e.time.value)};
    t.freeEases.erase(std::unique(t.freeEases.begin(), t.freeEases.end(),
                                  [](const FreeEaseKey& a, const FreeEaseKey& b) { return a.time == b.time; }), t.freeEases.end());
}

template <typename Map>
void position_tangents(Layer& l, const Map& map) {
    std::vector<SpatialTangent> kept;
    kept.reserve(l.positionTangents.size());
    for (SpatialTangent t : l.positionTangents) {
        t.time = map(t.time);
        if (!find_spatial_tangent(kept, t.time)) kept.push_back(t);
    }
    l.positionTangents = std::move(kept);
}

} // namespace aurea::retime_keys
