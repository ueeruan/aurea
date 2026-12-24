#pragma once
// "=Grupo#i/n" num grupo de UM teste só (varre o catálogo inteiro de efeitos ou várias cenas): a fatia
// passa para dentro do laço dele. As n fatias juntas cobrem tudo; sem fatia, roda tudo como sempre.
namespace aurea::test {
inline unsigned gItemSlice = 0;
inline unsigned gItemSlices = 1;
[[nodiscard]] inline bool in_slice(unsigned item) noexcept { return item % gItemSlices == gItemSlice; }
} // namespace aurea::test
