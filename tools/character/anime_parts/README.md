# AureaParts — partes do personagem desenhado

Rede do Aurea Live2D que separa um desenho em 14 partes (`rede.py`). É treinada do
zero; o app só leva `engine/assets/character/anime-parts.{param,bin}`.

1. Ilustrações: 14 arquivos de `alfredplpl/anime-with-caption-cc0` (CC0), 5.000 imagens,
   reduzidas a 1024 px em `img/`.
2. `rotula.py`: o modelo de partes do See-through (Apache-2.0) marca cada ilustração
   inteira e com zoom na cabeça → `data/`. Precisa do código dele em `dl/code` e dos
   pesos em `dl/teacher`. Nunca rodar em fp16: tudo vira roupa.
3. `treina.py v1 <minutos>`: treina a rede. Um terço dos exemplos vira desenho chapado
   de traço grosso com as MESMAS partes, que é onde o modelo do passo 2 erra. Uma em
   cada 25 ilustrações fica fora do treino e mede a IoU por parte.
4. `exporta.py runs/v1.pt engine/assets/character/anime-parts`: ncnn fp16, mais
   `.in`/`.ref` para conferir a conversão (não vão para o app).

Pasta de trabalho: variável `AUREA_PARTS_WORK` (padrão `build/l2dia`). Ao trocar o
modelo, atualize os SHA-256 em `engine/cmake/AureaHyperNeural.cmake` e no
`README.md` de `engine/assets/character`, e suba `kTraceVersion`.
