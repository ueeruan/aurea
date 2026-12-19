# Alight Motion 5.0.273 — fluxo de edição (estudo novo, 19/12/2026)

Estudo refeito do zero a pedido do dono, a partir do pacote
`com.alightcreative.motion_5.0.273.1028433` (APKMirror). Substitui o `AM_behavior_spec.md`
de 10/12 como referência do fluxo de edição.

Sala limpa: este arquivo descreve **comportamento e medidas**. Nenhum código, shader ou
asset do Alight Motion entra no AUREA. O material bruto (pacote, evidências do REA,
gravações e capturas) fica só em `build/reference/am-5.0.273-apkm-20261219/`.

## Como foi feito

| Parte | Ferramenta | Alvo |
|---|---|---|
| Identidade | REA `inspect_apk_signature` | `base.apk` do pacote: SHA-256 `91d409e4…`, certificado declarado `fd54e37f…`, o mesmo da cópia puxada da Play em 10/12. O Android aceitou o pacote como atualização do app da Play (mesma assinatura), o que confirma que é o app oficial. |
| Código | CLI do REA 7.1.0 + JADX headless 0.8.0 | `base.apk` do pacote (build 1028433). 50 029 classes; 640 com nome `com.alightcreative.*`, o resto ofuscado. Achados em `evidence/static/ACHADOS_ESTATICOS.md`. |
| Execução | emulador `Aurea_Play_API35` (1080 × 2400, 420 dpi, 1 dp = 2,625 px), gestos multitoque reais pelo console do emulador (`docs/rea/scripts/amkit.py`), leitura da árvore de UI e gravação de tela | build 1028425 entregue pela Play Store (mesma versão 5.0.273). |

Limites desta rodada:

- A execução foi no build da Play (1028425), não no do pacote (1028433): a checagem de
  licença da Play recusa a cópia instalada por fora, e isso não foi contornado.
- Tudo em emulador, sem vibração e sem medir tempo de quadro. n = 1 por medida.
- Projeto de teste 9:16, 1080 × 1920, 30 fps, só camadas de forma. Texto, mídia, áudio,
  câmera e grupo não foram exercitados.

Rótulos: **[exec]** visto em execução, **[código]** lido no pacote, **[inferido]**.

## 1. Tela do editor [exec]

Tela de 411 × 914 dp. De cima para baixo:

| Faixa | Altura | Conteúdo |
|---|---|---|
| Barra de cima | 41,9 dp | Sem seleção: sair, nome do projeto (editável), ajustes, exportar. Com camada: voltar, nome da camada (editável), parentesco, apagar, "⋯". |
| Prévia | 473,5 dp | A composição encaixada, margens escuras. Com seleção aparece a lupa (40 dp) no canto de cima à esquerda. |
| Barra de reprodução | 46,1 dp | 7 botões de 58,7 dp: desfazer, refazer, início, tocar, fim, copiar/colar, modo de prévia. |
| Linha do tempo | 280 dp | Cabeçote fixo no meio (x = 205,7 dp), relógio `mm:ss:qq` logo abaixo da régua. |
| Painel | 200 dp | Só com camada escolhida; cobre a parte de baixo da linha do tempo. |
| Botão "+" | 73 dp | Canto de baixo à direita, só sem seleção. |

**Menu "+"** (251 dp): abas Forma / Mídia / Áudio / Objeto-Elemento / Template (69 × 58 dp),
grade de miniaturas de 40 dp (7 por linha) e, à direita, coluna rápida de 58 dp com Desenho
livre, Desenho vetorial, Texto e fechar.

**Camada nova:** entra no tempo do cabeçote, com 2 s, na faixa de cima, já escolhida e com o
painel aberto.

## 2. Linha do tempo [exec]

| Item | Medida |
|---|---|
| Faixa | 28,2 dp de passo; clipe de 22,9 dp de altura |
| Cabeçalho da faixa | fixo à esquerda, 62 dp: olho (36 × 28 dp) + miniatura (32 × 27 dp) |
| Escala padrão | 101,7 dp por segundo (267 px/s; clipe de 2 s = 534 px). Não é guardada: reabrir o projeto volta ao padrão. |
| Rolagem | 1:1 com o dedo, na régua, no vazio **e sobre um clipe** (arrastar sobre o clipe não o move). Folga de ~6 dp (16–17 px) antes de andar. |
| Limites | para em 0 e no fim do projeto (o fim do último clipe encosta no cabeçote). A régua acaba no fim do projeto. |
| Trava de eixo | arrasto diagonal rola só na horizontal (com 3 faixas não há rolagem vertical). |
| Pinça | zoom proporcional à abertura dos dedos (534 → 97 px para 800 → 150 px de abertura), com o cabeçote parado. Só começa com os dedos a mais de ~27 mm um do outro (limite do detector padrão do Android): pinça de 200 → 700 px não fez nada, 500 → 1000 px dobrou. |
| Zoom mínimo | chega a ~1 px por segundo (o clipe de 2 s vira 2 px). Máximo: não medido. |
| Tocar no clipe | escolhe a camada e abre o painel. A faixa da escolhida ganha as alças de aparar. |
| Tocar na régua | limpa a seleção. |
| Segurar e arrastar o clipe | parado 100 ms ou 250 ms: nada (a linha do tempo rola). Parado 400 ms ou mais: o clipe segue o dedo **no tempo**, 1:1, sem mudar a seleção e sem trocar de faixa (arrastar na vertical não reordena). |
| Segurar o clipe parado | nada além do realce (a barra cresce 1,04× e volta). |
| Segurar o cabeçalho da faixa | entra na **seleção múltipla** (ver §5). |
| Alças de aparar | abas de 30 dp **fora** das pontas do clipe ("‹" e "›"), só na camada escolhida. Arrastar apara 1:1 (−100 px → −102 px no fim; +80 px → +75 px no começo), sem precisar segurar. |
| Rótulo do clipe | gruda na borda visível quando o começo do clipe sai da tela. |

## 3. Prévia: mover, escalar, escolher [exec]

Esta é a parte que mais difere do AUREA de antes.

| Situação | Gesto | Resultado |
|---|---|---|
| Nada escolhido | tocar numa camada | escolhe (painel abre) |
| Nada escolhido | arrastar sobre uma camada | **escolhe e não move** neste gesto |
| Camada escolhida | arrastar sobre ela | move 1:1 na tela (+200, +150 px → +202, +151,5 px) |
| Camada escolhida | arrastar **no vazio** | **move a escolhida** (0, −200 px de tela → −312,8 px do projeto = −202,7 px de tela) |
| Camada escolhida | arrastar começando **sobre outra camada** | **move a escolhida**; a seleção não troca (+100, +60 px → +157,1, +94,3 px do projeto) |
| Camada escolhida | pinça em qualquer ponto | **escala a escolhida** pela razão da abertura (500 → 800 px: 118 → 188 px = ×1,59), em torno do ponto entre os dedos (a camada se afasta dele) |
| Camada escolhida | alça de canto | escala a camada; alça do meio do lado escala só aquele eixo (o círculo virou elipse) |
| Camada escolhida | tocar no vazio | limpa a seleção |
| Camada escolhida | tocar em outra camada | a seleção **não trocou** em 2 tentativas (continua a anterior) |

- A caixa da escolhida tem 8 alças redondas e é desenhada também fora da composição (sobre a
  margem escura); o conteúdo é cortado na borda da composição.
- A lupa da prévia troca os gestos para mover/ampliar a vista. Não foi exercitada.

## 4. Painel da camada e "Move & Transform" [exec]

**Painel da camada (forma), 200 dp:**

1. Linha de 38 dp: Velocidade, Aparar começo, Dividir, Aparar fim, Áudio (70,5 dp cada).
2. Linha de 57 dp: Cor e preenchimento, Borda e sombra, Mistura e opacidade (118 dp cada).
3. Linha de 57 dp: Mover e transformar, Editar forma, Presets, Efeitos (87 dp cada).

**Move & Transform:** a barra de cima passa a mostrar só voltar + o nome do painel. As alças
da caixa somem na prévia (fica o ponto do pivô).

| Lado | Conteúdo |
|---|---|
| Esquerda (60 dp, 4 botões de 50 dp) | voltar, keyframe, curva, "⋯" (na aba Mover: *Reset Location*, *Reset Transform*) |
| Centro (292 × 200 dp) | o controle da aba |
| Direita (60 dp) | abas Mover, Girar, Escalar, Inclinar |

| Aba | Controle do centro | Medidas |
|---|---|---|
| Mover | trackpad com X, Y, Z em cima (tocar no número abre a digitação) | trackpad: +100 px do dedo → +88 a +96 px **do projeto** (≈ 1 px de tela = 1 px do projeto; passo fino). Prévia: +100 px de tela → +157 px do projeto (1:1 na tela). Pinça na prévia: move, não escala. |
| Girar | disco com botão na borda e o ângulo grande no meio | arrasto reto no trackpad/prévia não mudou nada; o giro é pelo disco. Não medido. |
| Escalar | Largura e Altura (px) com o cadeado entre elas + régua de passo fino | régua: +100 px → −0,3 % (arrastar para a direita diminui). Prévia: arrasto não faz nada; pinça 500 → 750 px = ×1,43. |
| Inclinar | X e Y em graus + duas réguas | régua Y: +100 px → −0,8° |

**Voltar** (do sistema ou a seta): Move & Transform → painel da camada → sem seleção → sai do
projeto.

## 5. Seleção múltipla [exec]

Segurar o **cabeçalho** de uma faixa entra no modo (varrer o dedo pelos outros cabeçalhos soma
cada camada); pelo código, segurar uma camada na prévia sem nada escolhido também entra:

- Barra de cima verde: ✕, "N layers selected", Agrupar, Agrupar com máscara, Agrupar e
  excluir, Apagar e "▶". O "▶" troca para a segunda página: alinhar na tela (esquerda,
  centro, direita, topo, meio, base) e distribuir (vertical, horizontal).
- Cada cabeçalho de faixa vira uma caixa de marcar (tocar marca/desmarca).
- Aparece "≡" na ponta direita das faixas.
- Barra de baixo (42 dp): estender até o começo, mover para a esquerda; alinhar à esquerda,
  distribuir e alinhar à direita **no tempo**.

Reordenar faixas: arrastar o "≡" segurando 200 ms não reordenou. Medido depois: com ~500 ms no
"≡" (35 dp) ou no fundo vazio da faixa, reordena (ver §13).

## 6. O que o código do pacote diz [código]

Leitura pelo REA (74 chamadas) de `EditActivity`, `TimelineLayoutManager`, `RecyclerViewEx`,
`ControlPad`, `RotateView`, `ValueSpinner` e das classes ofuscadas que elas usam. Detalhe,
com o nome ofuscado de cada método, em
`build/reference/am-5.0.273-apkm-20261219/evidence/static/ACHADOS_ESTATICOS.md`.
Os nomes estão ofuscados e o descompilador duplicou trechos em alguns métodos: onde isso
aconteceu o achado está marcado como incerto naquele arquivo.

**Linha do tempo**

- Cabeçote fixo no meio; o conteúdo rola. `tempo = (x − largura/2 + rolagem) × 1000 / px por segundo`.
- Rolagem de 0 até a duração total, sem elástico; a inércia é a da lista padrão do Android.
- Trava de eixo: horizontal se `|dx|` passa a folga do sistema e `|dx| ≥ |dy|`; senão vertical.
- Zoom: base de 100 dp/s, contínuo, mínimo de 1 px/s, **sem máximo no código lido**. Âncora no
  foco da pinça. O detector é próprio (não usa o `ScaleGestureDetector`) e pede 2 mm entre os
  dedos — isso **diverge** do que vi em execução (pinça de 200 → 700 px sem efeito); fica
  como dúvida aberta.
- Segurar o clipe por 95 % do tempo de toque longo do sistema (~380 ms) ativa o arrasto: a
  barra cresce para 1,04× em 130 ms. O arrasto é só no tempo, arredonda para o quadro e
  **não tem ímã**.
- Auto-rolagem na borda durante o arrasto: zona de 38 dp, 120 dp/s vezes um fator de 1 a 5
  (até 600 dp/s), passo a cada 16 ms.
- Camada escolhida: a linha do tempo passa a mostrar só ela. Alças de 30 dp (opacidade 0,2
  parada, 0,3 tocada). Um keyframe a menos de 30 dp do dedo é pego no lugar da barra. Aparar
  deixa no mínimo 1 quadro.
- Reordenar é um arrasto vertical à parte: faixa alvo = `arredonda(faixa inicial + Δy / 28 dp)`.
  O gatilho não foi lido.
- Seleção múltipla: segurar o cabeçalho (70 dp) alterna a camada e vibra; passar o dedo pelos
  outros cabeçalhos soma cada um.
- Tocar na régua (42 dp de cima) pula para o marcador a menos de 21 dp, ou para o
  próximo/anterior conforme a metade tocada. Em execução, com camada escolhida, o toque na
  régua só limpou a seleção.

**Prévia**

- Nada escolhido: o toque pega a última camada da lista que passa no teste de acerto (sem
  ciclo para a de baixo); segurar entra na seleção múltipla; **arrastar não move nada**.
  Dois dedos movem/ampliam a vista (só com a seleção vazia); toque duplo com dois dedos
  alterna entre 100 % e o zoom anterior.
- Uma escolhida: um dedo move **de qualquer ponto**, sem ímã. Dois dedos fazem escala
  uniforme em torno do foco mais deslocamento; **não há giro com dois dedos**.
- Toque duplo sobre a camada abre o editor do tipo; toque fora limpa a seleção.
- Várias escolhidas: um dedo move todas juntas.

**Mover e transformar**

- Abas: mover, escalar, girar, inclinar, pivô.
- Trackpad: 1 px do dedo = 1 unidade da cena. Com a aceleração ligada, multiplica por
  `(velocidade / 600 px/s)^1,1`, entre 0,5 e 2,5. Tocar numa borda empurra 1 unidade.
- Disco de girar: encaixa a cada 45° (±2°); tocar no número abre a digitação.

**Fluxo**

- Escolher uma camada troca a linha do tempo, abre o painel (200 dp) e a barra de ação, cada
  um com animação de 100 ms.
- Voltar: fecha o painel aberto → sai da tela cheia → sai da seleção múltipla → fecha um
  nível → salva e sai do projeto.

**Não lido no código:** zoom máximo, gatilho da reordenação (medido por gesto, §13), alvos e distância do ímã da prévia
(`SnapGuide`), alças de canto e giro na prévia, e o fragmento do Mover e transformar (ordem
das abas, passo da régua, criação de keyframe).

## 7. AUREA × Alight Motion

O AUREA já tinha a mesma estrutura: barra de reprodução, linha do tempo com cabeçote no meio,
painel da camada com as mesmas linhas, Move/Rotate/Scale/Skew com trackpad e XYZ. Medido no
AUREA Beta do emulador (build de 10/12) com a mesma bateria:

| Gesto | Alight Motion | AUREA antes | AUREA agora |
|---|---|---|---|
| Arrastar no vazio com camada escolhida | move a escolhida | nada | **move a escolhida** (v2) |
| Arrastar sobre outra camada com uma escolhida | move a escolhida | escolhia e movia a outra | **move a escolhida** (v2) |
| Pinça fora da camada escolhida | escala a escolhida | ampliava a vista | **escala a escolhida** (v2; a lupa devolve a vista) |
| Arrastar sobre camada sem seleção | só escolhe | escolhia e movia | **só escolhe** (v2) |
| Tocar em outra camada com uma escolhida | não troca | trocava a seleção | **solta a seleção; o toque seguinte escolhe** (v2) |
| Pinça: âncora da escala | ponto entre os dedos, sem giro | a própria camada, com giro | **ponto entre os dedos, sem giro** (v2; ver §11) |
| Tocar no vazio da prévia | limpa a seleção | limpa a seleção | igual |
| Trackpad do Mover | +100 px → +89 px do projeto | +100 px → +81 px | igual ao de antes |

"v2" = só com a interface nova ligada (`UiV2.ligada`, o padrão desde a 1.2.0). Com a v1 dos
Ajustes tudo volta a ser como antes. A regra é uma função pura, igual nas duas plataformas:
`StageMath.flowDrag` e `StageMath.flowPinchAnywhere` (`StageMath.kt` e o `StageMath` no fim de
`PreviewMetalView.swift`), com teste em `StageMathTest`.

Não comparado nesta rodada (precisa de bateria própria no AUREA): limiar de segurar o clipe,
seleção múltipla pela linha do tempo, tocar na régua, rolagem sobre o clipe, tempo e duração
da camada nova, comportamento de cada aba do Move & Transform na prévia.

## 8. Estado da mudança no AUREA (19/12/2026)

| Plataforma | Implementação | Compilação | Validação |
|---|---|---|---|
| Android | `Stage.kt` + `StageMath.kt` | `:app:assembleDebug -PaureaAbi=x86_64` passou; `StageMathTest` passou (4 testes novos) | Emulador Pixel 6 API 35, build de debug, n = 1 (tabela abaixo). Sem aparelho físico. |
| iOS | `PreviewMetalView.swift` (regra e `StageMath` no fim do arquivo) | **não compilado** (sem Mac nesta sessão) | **não validado** |
| Aurea PC | fica de fora de propósito (`PlatformFeatures.desktopAe`) | não recompilado | — |

Emulador, AUREA de debug, projeto 9:16 com um círculo:

| Teste | Gesto | Resultado |
|---|---|---|
| V1 | camada escolhida, arrasto de +100, +100 px começando na margem vazia da prévia | posição 540, 960 → 786,69, 1206,54 (1:1 na tela, com a prévia a 0,405×) |
| V2 | camada escolhida, pinça 300 → 450 px acima da camada | tamanho 324 → 486,7 (×1,50) |
| V3 | nada escolhido, arrasto sobre a camada | a camada fica escolhida e **não anda**; o arrasto seguinte anda |
| V5 | lupa ligada, arrasto no vazio | a camada não anda |

Não testado no emulador: o arrasto começando sobre **outra** camada com uma escolhida e o
mover em grupo a partir do vazio (os dois só pelo teste de unidade da regra); a v1 ligada nos
Ajustes; camadas 3D, câmera e luz; tablet.

## 9. Linha do tempo: AUREA × Alight Motion (19/12/2026, 2ª rodada)

Mesma bateria no AUREA de debug (emulador, Composição, v2 com a "Animação clássica" ligada,
que é o padrão):

| Item | Alight Motion | AUREA medido | Situação |
|---|---|---|---|
| Escala padrão | ~267 px/s | −400 px de dedo → 1 s 13 q (≈ 267 px/s) | igual |
| Rolar sobre um clipe | rola, não move | rola, não move | igual |
| Limite da rolagem | fim do projeto no cabeçote | fim do conteúdo no cabeçote (00:10:00) | igual |
| Segurar e arrastar o clipe | 250 ms não pega, 400 ms pega | 250 ms não pega, 400 ms pega (+141 px de +150) | igual |
| Aparar pelas alças | 1:1, sem segurar | −100 px → −100 px; +80 px → +71 px | igual |
| Tocar na régua | limpa a seleção | limpa a seleção | igual |
| Seleção múltipla | segurar o **cabeçalho**; varrer soma as outras | `omegaHoldHeader` (mesma regra) | igual pelo código; não testado no emulador |
| Camada nova | no cabeçote, faixa de cima, escolhida | idem | igual |
| Duração da camada nova | **2 s** (forma, texto e nulo medidos) | do cabeçote ao fim da composição (10 s) | **mudou** |
| Camada escolhida | a linha do tempo mostra **só a faixa dela** | mostrava todas (desde a 1.1.6) | **mudou** |
| Inércia ao soltar | sim (a da lista do Android) | não, com a "Animação clássica" | **mudou** |
| Pinça | âncora no foco dos dedos | em volta do cabeçote, com a "Animação clássica" | **mudou** |
| Ímã ao mover, aparar e arrastar keyframe | não tem | tinha (0, marcas, bordas das outras camadas) | **mudou** |
| Reordenar | arrasto vertical à parte | pela alça ≡ / fundo da linha | igual pelo código |

O que mudou no AUREA (pedido do dono: "tudo deve ser idêntico ao do AM"):

- **Camada nova com 2 s.** Opção nova do motor, `Engine::set_new_layer_seconds` (0 = regra de
  antes), usada por `new_layer_end_locked`: texto, forma, nulo, luz, partículas, imagem,
  modelo, texto 3D e imagem 3D. Não passa do fim da composição. Vídeo e áudio continuam com a
  duração da mídia. As interfaces ligam com 2 s quando a v2 está ligada (Android:
  `EditorStore`; iOS: `AureaModel`). O Aurea PC não chama. No Alight Motion só medi forma,
  texto e nulo; os outros tipos seguem a mesma regra por inferência.
- **Só a faixa escolhida.** O padrão de "mostrar todas" (`showAllLayers`) passa a ser
  desligado com a v2; o chip da linha do tempo volta a mostrar todas. Isso desfaz, com a v2,
  a mudança da 1.1.6 ("quando eu clico só em uma camada as outras somem").
- **Inércia e âncora da pinça** valem com a v2 ligada, também com a "Animação clássica"
  (antes só com ela desligada). No Android sem a "Animação clássica" desligada a inércia usa o
  decaimento nativo do Android, o mesmo da lista que o Alight Motion usa; no iOS, τ = 0,35 s.
  Isso desfaz, com a v2, dois pedidos anteriores do dono (1.1.6 e 18/12, item 9).
- **Prazo de segurar na v2 sem a "Animação clássica":** saiu o de ~220 ms do estudo de 10/12;
  vale 95 % do toque longo (~380 ms), como o código do Alight Motion.
- **Ímã desligado por padrão** na Composição com a v2 (`snapping`). A opção "Ímã" dos ajustes
  do projeto continua ligando. Na Edição (trilha magnética) e no Aurea PC nada muda.

| Plataforma | Implementação | Compilação | Validação |
|---|---|---|---|
| Motor | `Engine.hpp`, `Engine.cpp`, teste novo em `engine/tests/Beta008Scenarios.inl` | ver §10 | teste de host **não rodado** |
| Android | `TimelineController.kt`, `TimelineMath.kt`, `Timeline.kt`, `EditorStore.kt`, `AureaEngine.kt`, `aurea_jni.cpp` | ver §10 | ver §10 |
| iOS | `TimelineView.swift`, `TimelineMath.swift`, `AureaModel.swift`, `AureaEngine.h/.mm` | **não compilado** | **não validado** |

## 10. Validação da linha do tempo (19/12/2026)

- **Compilação (Android):** `:app:assembleDebug -PaureaAbi=x86_64` passou, com o motor
  recompilado.
- **Testes de unidade (Android):** `StageMathTest` e todos os `editor.timeline.*`: 168 testes,
  0 falhas. O `UiV2GesturesTest` foi atualizado para o prazo de 380 ms.
- **Teste do motor:** `NewLayerSeconds` escrito em `engine/tests/Beta008Scenarios.inl`,
  **não compilado nem rodado** (não montei o build de host).
- **iOS e Aurea PC:** não compilados.

Emulador Pixel 6 API 35, AUREA de debug, projeto novo 9:16, n = 1:

| Teste | Gesto | Resultado |
|---|---|---|
| T1 | adicionar um círculo no cabeçote em 0 | clipe de 522–534 px = 2 s (antes: até 10 s) |
| T2 | adicionar um quadrado com o cabeçote em 00:00:21 e deixá-lo escolhido | a linha do tempo mostra só a faixa do quadrado (chip "All"); sem seleção voltam as duas; o quadrado começa no cabeçote e tem 2 s |
| T3 | arremesso de −250 px em 100 ms na régua | a vista seguiu sozinha até o fim do conteúdo (mais de 373 px) |
| T4 | pinça ×2 com o foco em x = 760 px | o começo do clipe foi de 543 para 311 px (âncora nos dedos daria ~320; no cabeçote ficaria em 543) |

Não testado no emulador: o ímã desligado (mover, aparar e keyframe), a opção "Ímã" dos
ajustes religando, a seleção múltipla pelo cabeçalho, o prazo de segurar com a "Animação
clássica" desligada, a Edição (trilha magnética) e projetos antigos abertos com a v2.

## 11. Move & Transform: AUREA × Alight Motion (19/12/2026, 3ª rodada)

Medidas novas no Alight Motion (camada quadrada de 200 px, projeto 1080 × 1920):

| Aba | Medida |
|---|---|
| Mover | tocar na borda do trackpad empurra 1 unidade (esquerda: X −1; baixo: Y +1). Menu "⋯": *Reset Location*, *Reset Transform*. |
| Girar | o disco é 1:1 com o ângulo do botão (0 → 30° girou 30,7°); a 43° a camada ficou em 45° (encaixe); em 0° o botão fica **à direita** (3 h). Na prévia, um dedo em arco, um dedo reto e dois dedos girando **não fazem nada**. Menu: *Reset Rotation*, *Reset Transform*. |
| Escalar | régua: +100 px de dedo → −8 px de tamanho; −100 → +7; −200 → +15; rápido igual ao lento. Ou seja, ~1 px de tamanho por risco de 5 dp, sem redução no arrasto lento. Com o cadeado aberto a régua mexe só na largura. Menu: *Reset Scale*, *Reset Transform*. |
| Inclinar | régua X: +100 px → −0,5°; −200 px → +1,5° (~0,1° por risco). Menu: *Reset Skew*, *Reset Transform*. |

O painel do AUREA já tinha as mesmas peças (trackpad com XYZ, disco, réguas com cadeado, menu
com os mesmos "Reset"). O que mudou, com a v2 no toque:

| Item | Alight Motion | AUREA antes | AUREA agora |
|---|---|---|---|
| Ganho do trackpad | 1 px do dedo = 1 unidade da cena | largura do projeto / 360 por dp (1,14 un/px aqui; cresce com o projeto) | 1 px = 1 unidade |
| Zero do disco | botão à direita | botão no alto | botão à direita |
| Régua de Escalar | 1 px de tamanho por risco de 5 dp, ganho constante | 0,5 % do lado maior por dp, ¼ no arrasto lento | 0,5 % do lado maior por dp, ¼ no arrasto lento (a medida do Alight Motion foi usada na 1.2.4 e o dono achou lenta demais) |
| Régua de Inclinar | 0,1° por risco de 5 dp | 0,2° por dp (0,1° por ponto no iOS), ¼ no arrasto lento | 0,02° por dp, ganho constante |
| Prévia na aba Mover | um dedo move; dois dedos não escalam | um dedo movia; pinça escalava e girava | um dedo move; dois dedos não fazem nada |
| Prévia na aba Girar | nada | movia e escalava | nada |
| Prévia na aba Escalar | pinça escala; arrasto não move | movia e escalava | pinça escala; arrasto não move |
| Prévia na aba Inclinar | nada (pelas medidas dos valores) | movia e escalava | nada |
| Pinça da camada | escala em torno do foco dos dedos, sem giro | escala no lugar, gira além de 4°, gruda em 100 % | em torno do foco, sem giro e sem grude (camadas 2D) |

Continuam diferentes de propósito, por serem extras do AUREA que não mudam o fluxo: o botão
de expressão ("="), o modo "Fine" do trackpad e os itens a mais do menu "⋯". O desenho das
abas foi trocado depois (§12).

Onde: `StageMath.flowFaceGestures` (regra por aba, igual em Kotlin e Swift), `Stage.kt` /
`PreviewMetalView.swift` (pinça focal e bloqueios por aba), `TransformMoveFace.kt` /
`TransformView.swift` (ganho do trackpad), `RotationDial.kt` / `TransformView.swift` (zero do
disco), `TransformScaleSkew.kt` / `TransformView.swift` (réguas), `PropertyControls.kt` /
`DesignSystem.swift` (ganho constante, opção `steady` do arrasto de valor).

Validação (Android): `:app:assembleDebug` passou; 262 testes de unidade sem falha
(`StageMathTest`, `editor.timeline.*`, `editor.panels.*`). No emulador, n = 1, quadrado de
324 px num projeto novo:

| Teste | Gesto | Resultado |
|---|---|---|
| M1 | trackpad +100 px | X +68 (saindo do encaixe do centro, que segura alguns px) |
| M2 | aba Mover, arrasto de +100 px na prévia | X +246,7 (1:1 na tela a 0,405×) |
| M3 | aba Mover, pinça 300 → 500 px | nada muda |
| S1 | aba Escalar, pinça 300 → 500 px com foco fora da camada | 324 → 542,1 (×1,67); a camada se afastou do foco como previsto; sem giro |
| S2 | aba Escalar, arrasto na prévia | posição não muda |
| S3–S5 | régua de Escalar −100 / +100 / −200 px | +6,2 / −6,2 / +13,9 px (AM: +7 / −8 / +15) |
| K1–K2 | régua de Inclinar X −200 / +100 px | +1,4° / −0,6° (AM: +1,5° / −0,5°) |
| R1 | aba Girar, arrasto na prévia | posição não muda |
| D1 | disco em 0° | botão à direita |

iOS: escrito, **não compilado nem validado**. Não testado no emulador: aba Inclinar na prévia,
toque na borda do trackpad depois da mudança de ganho, camadas com pai, camadas 3D e câmera
(seguem o caminho antigo da pinça).

## 12. Abas do Move & Transform em coluna (19/12/2026, 4ª rodada)

Com a v2 no toque, as abas do Mover e transformar deixaram a faixa de cima e viraram uma
coluna de ícones à direita, sem rótulo visível, como no Alight Motion. Os ícones são os do
AUREA; nenhum foi copiado. O nome da aba continua na descrição (TalkBack/VoiceOver).

- **Largura:** as duas colunas têm 60 dp em telas de 400 dp ou mais (medida do Alight Motion).
  Em telas menores ficam em 46 dp, porque com 60 a grade de 9 pontos do Pivô era cortada em 360 dp.
- **Pivô:** continua no segundo toque na aba Mover.
- **Onde:** opção `iconTabs` do `PanelFrame` (`PanelChrome.kt` / `DesignSystem.swift`), ligada só
  em `TransformPanel.kt` / `TransformView.swift`. Os outros painéis, o painel alto do tablet, a
  v1 e o Aurea PC não mudam. **Na 5ª rodada** (§13) a coluna de ícones passou a valer para os outros
  painéis com abas.
- **Ainda diferente:** a altura do painel. No Alight Motion são 200 dp; no AUREA o painel é mais
  alto e as células acompanham (~84 dp em vez de 50).

Validação (Android): build ok e 288 testes sem falha. No emulador, as quatro abas abrem o
conteúdo certo em 411 dp e em 360 dp, o segundo toque abre o Pivô e o seguinte volta ao Mover,
e trocar de aba não altera a rotação. iOS: escrito, **não compilado**. Não testado: tablet,
fonte grande do sistema, TalkBack, RTL e camada de câmera (três abas).

## 13. Corte, reordenação e a gravação do dono (19/12/2026, 5ª rodada)

Fontes: bateria de gestos no Alight Motion do emulador e uma gravação de tela do dono usando o
Alight Motion no iPhone (384 × 832, 69,6 s; intervalo mediano entre quadros 16,7 ms, máximo
51,7 ms). Medidas da gravação têm n = 1.

| Comportamento | Alight Motion | AUREA (v2) |
|---|---|---|
| Dividir no cabeçote | a metade da direita vai para o topo da pilha, com o mesmo nome | igual (`Engine::set_split_to_top`); quem está num recorte fica no lugar |
| Aparar no cabeçote | mantém a seleção; para no fim da mídia | igual |
| Reordenar | ~500 ms no "≡" ou no fundo vazio | igual; a faixa levantada fica translúcida, as outras abrem espaço animadas e a reprodução não para |
| Seleção múltipla | segurar o cabeçalho; tocar em outro cabeçalho soma | igual; tocar no clipe sai do modo |
| Pontas da linha do tempo | elástico nos dois eixos, volta com ω ≈ 9–10/s | igual (mola com amortecimento 1, rigidez ≈ 90) |
| Barras de rolagem | finas, somem sozinhas | igual |
| Troca de painel | empurra da direita em 0,10–0,12 s | igual |
| Arrastar na prévia | sem ímã | igual, com linhas-guia |

Pedidos do dono que não vêm do Alight Motion: símbolos de **3D** e de **desfoque de movimento**
no cabeçalho de cada faixa (o segundo lê `kLayerRowFlagMotionBlur`, novo), **▶ no centro da barra
de reprodução**, **tracinho** para subir e descer a tela e a volta do botão de **marcar batidas**.

Diferenças mantidas: as alças de redimensionar seguem 1:1 com o dedo (lá são 1,25–1,3×), o menu
"⋮" continua, o botão de qualidade saiu da barra por padrão (volta em Personalizar o app).

## 14. Painéis 3D e Legendas no formato de parâmetros (19/12/2026, 6ª rodada)

O formato observado: trilho à esquerda com ‹, ◆, curva e ⋯; no meio, cartões com título que
recolhe ("▼ Nome"); cada parâmetro é uma linha com rótulo, régua de riscos e caixa de valor; a
linha tocada acende e o ◆ do trilho passa a ser dela; abas em coluna de ícones à direita.

- **Componentes:** `AmParams.kt` e `AmParams.swift`, só com a v2 no toque. Painéis antigos leem
  `LocalAmParams` / `\.amParams` e trocam de desenho sem duplicar a regra de edição.
- **3D:** cor e material, imagem, luz, sombra, ambiente (pronto, luz, chão, efeitos, qualidade),
  forma e partes, texto e imagem 3D, modelo importado, terreno, nuvem, Rig, captura de movimento
  e névoa da câmera.
- **Legendas:** `CaptionAmPanel.kt` e `CaptionAmPanel.swift`; abas Lista, Estilo, Ajustes e
  Modelos. O arrasto inteiro de uma régua, ou a sessão do seletor de cor, é um passo de desfazer.
- **Ficam como estavam:** modo Edição e Aurea PC.

Validação Android (emulador, n = 1): forma, terreno, nuvem, câmera, imagem 3D e modelo com
animação abertos em todas as abas; legenda criada de um SRT, tamanho 6,5 % → 5,5 % num arrasto,
um Desfazer volta a 6,5 % e Refazer devolve 5,5 %. **Não testado:** Rig e captura de movimento num
modelo humanoide, TalkBack, fonte grande, RTL, tablet e aparelho físico.

iOS: ver o estado da compilação em `CHANGELOG_UI_V2.md`. Nenhuma tela foi vista num iPhone.
