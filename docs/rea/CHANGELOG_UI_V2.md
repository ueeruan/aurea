# UI v2 (teste) — o que mudou

Branch `feat/ui-v2-rea`, sem push. Tudo fica atrás da flag `ui_v2`, gravada no aparelho:

- **Android:** a opção só aparece nos builds debug, alpha, uiTest e **beta** (`com.aurea.aurea.beta`, "AUREA Beta"). O beta já vem com ela ligada. Em release a opção nem aparece.
- **iOS:** a opção aparece em DEBUG e no TestFlight, e vem desligada.
- **Volta à v1:** depois de 2 aberturas seguidas com crash, o app volta sozinho para a v1 e avisa nos Ajustes.

## Por item

| Commit | Item | Android | iOS |
|---|---|---|---|
| `94033add` | Base: build beta, flag, opção "Interface nova (teste)", volta à v1 depois de 2 crashes | compilado | escrito, não compilado |
| `e5f0f4e8` | Timeline: aparar pela borda também na visão geral, inércia do scrub (τ ≈ 156 ms), pinça ancorada nos dedos, segurar ~220 ms para pegar o clipe, cabeçote como alvo do encaixe | compilado, testes de unidade OK, aparar e inércia vistos no emulador | escrito, não compilado |
| `a7919442` | Painel por cima da timeline: o preview não encolhe ao abrir o painel, a curva ou a doca | compilado, doca vista no emulador | escrito, não compilado |
| `0311b580` | Efeitos: o efeito novo abre nos parâmetros, as categorias não mudam de lugar, toque duplo no rótulo volta ao padrão (com desfazer e háptico) | compilado | escrito, não compilado |
| `2048be2b` | Deslizar o painel 56 dp para baixo fecha | compilado | escrito, não compilado |

## Correções da revisão independente

Um subagente leu o diff sem ver as minhas conclusões e apontou 12 problemas. Corrigidos nas duas plataformas:

- **Alças na visão geral:** o toque já aparava, mas a alça não era desenhada. Agora aparece (vista no emulador).
- **Volta à v1 (Android):** o CrashReporter só roda depois de 3 s, então uma queda logo na abertura nunca contava. Agora a abertura deixa uma marca, limpa aos 3 s (também quando o sistema recria a tela). Uma marca presa conta como falha na abertura seguinte. No emulador, 2 quedas → a 3ª abertura vem na v1 com o aviso.
  Efeito colateral: fechar o app à força nos primeiros 3 s também conta como queda.
- **Inércia (Android):** a animação continuava ~0,7 s depois de a vista parar e engolia o toque. Agora para a 12 dp/s, como o iOS. O soltar do dedo entra no cálculo da velocidade: dedo parado antes de soltar não desliza.
- **Painel com a divisa já arrastada:** o painel e a doca ficavam espremidos em ~96 dp. Agora a prévia só fica fixa quando está no tamanho automático.
- **Pinça:** as duas plataformas guardam o quadro sob os dedos no começo da pinça. No iOS a pinça pausa como no Android, e com um dedo só a vista não pula.
- **Deslizar para fechar:** só vale começando na faixa de cima do painel (48 dp/pt). Rolar a lista não fecha mais.
- **iOS:**
  - o scrub do motor fecha se a timeline sumir durante a inércia;
  - o rótulo da v1 não recebe mais o gesto de toque duplo.
- **Efeito novo (Android):** só abre sozinho se nenhum outro estiver aberto, como no iOS.

Ficaram sem correção:

- O encaixe usa o cabeçote do começo do gesto.
- No iOS, a opção aparece também na revisão da Apple (recibo sandbox). No iOS não existe build com a v2 ligada de fábrica.

## Segunda rodada (os itens que tinham ficado de fora)

| Commit | Item | O que mudou |
|---|---|---|
| `674d545c` | Hápticos | A régua vibra uma vez ao encostar no mínimo ou no máximo, nos efeitos e no inspetor. Empurrar mais contra o limite não vibra de novo. O encaixe no centro do palco **já vibrava** nas duas plataformas (Stage.kt e PreviewMetalView.swift). O gap da Fase 2 veio do emulador, que não vibra. |
| `5cf3a571` | ‹ › nos efeitos | Com um efeito aberto, o ⋯ do trilho (antes apagado) oferece "Keyframe anterior" e "Próximo keyframe" do parâmetro ativo. É o mesmo lugar onde o Transformar já tem os dois. |
| `75c6aea7` + (este) | Teclado sem diálogo | O teclado numérico abre dentro da área do painel. Em cima ficam o visor, ✕ e OK. Embaixo, duas fileiras de 10 teclas (1–0 e as contas). Tudo cabe nos ~200 dp do painel sem rolar. A timeline e a prévia continuam à vista e tocáveis. O voltar do sistema fecha só o teclado. No Android vale para os painéis abertos pelo editor. Teclados de outras telas (exportar, ajustes do projeto) continuam como folha. |
| (este) | Qualidade cheia depois do gesto | O motor ganhou `set_quick_refine`: com a prévia parada, o refino sai 100 ms depois do último quadro (v1: 250 ms). Ao soltar, o motor já redesenhava na qualidade normal. Agora a resolução e os efeitos cheios chegam em ≤ 150 ms mais o tempo do quadro. Os dois prazos estão travados com `static_assert`. A opção é ligada pela v2 na abertura do motor. Trocar a opção com o motor aberto só vale na próxima abertura. |

**Keyframes só do parâmetro ativo: já existia na v1.** Com um painel aberto, a linha da camada mostra fortes só os losangos do parâmetro do painel e apaga os outros:

- Android: `buildFocusedRow` e `store.timelineFocus`, coberto por `TimelineEmphasisTest`.
- iOS: `model.timelineFocus`.

Isso vale para Transformar, Efeitos, Bordas, Cor, Máscara e outros painéis. O benchmark da Fase 2 (tarefa 10) dizia que a v1 não filtra, e isso está errado. Não sei por que a medição não viu o filtro: não repeti a tarefa no emulador.

**No emulador (Pixel 6 API 35, adb, n=1):**

- **Teclado no painel:**
  - Tocar em 100% na opacidade abre o teclado no lugar do painel, com a timeline à vista.
  - Digitar 5, 0 e OK grava 50%, e a prévia muda na hora.
  - O voltar do sistema fecha só o teclado.
- **‹ › nos efeitos:** não testado no emulador, só compilado.
- **Refino rápido:** não medido. O `assembleBeta` compilou o motor com os `static_assert`.

## Presets de texto com a animação real (10/12)

Pedido do dono: os cartões de presets mostravam um "Aa" desenhado pela interface, que não era a animação do preset. Agora mostram quadros que o próprio motor desenhou.

- **Gerador:** `engine/tools/text_preset_preview_renderer.cpp` (alvo `aurea_text_preset_preview_renderer`, fora do build normal). Para cada preset ele cria um projeto 360 × 360, escreve "Aurea / Editor" na Roboto do app, aplica o preset e captura 45 quadros de 2 em 2 (15 fps, 3 s).
- **Empacotador:** `tools/build_text_preset_previews.py`. Um atlas JPEG de 144 px por preset em `engine/assets/text_presets/` (44 presets, 1,9 MB). O preset 25 é só 3D e não gera quadros.
- **Android:** `TextPresetPreviewPlayer.kt`, ligado na faixa Presets e no "Ver tudo".
- **iOS:** `TextPresetPreview.swift`, ligado nas mesmas duas telas, com os recursos no projeto do Xcode.
- **Nas duas plataformas:**
  - O último quadro fica parado 0,9 s antes de recomeçar.
  - O recorte guarda as duas linhas do texto.
  - Presets salvos pelo usuário continuam com o desenho antigo, porque não têm quadros.
- **Sem a chave `ui_v2`:** vale para todas as versões, porque troca só a prévia.
- **Para regerar:** compile o alvo numa pasta de build nova (MSVC em pt-BR não acompanha mudança de header) e passe `CMAKE_RC_COMPILER` e `CMAKE_MT` do Windows Kits. Depois rode `python tools/build_text_preset_previews.py <exe> build/text-preset-previews`, com as DLLs do FFmpeg no PATH.
- **Validação:**
  - **Emulador (Pixel 6 API 35, n=1):** a faixa e o "Ver tudo" animam (Type in digitando, Decode embaralhando, Password reveal com asteriscos), sem cortar o texto.
  - **iOS:** não compilado.

## Ícones encorpados na barra e no painel da camada (10/12)

Pedido do dono: ícones mais fortes e bonitos, que mostrem de verdade o que cada botão faz. São 40 ícones, desenhados para o AUREA (nenhum copiado de outro app), com traço de 2,2 na caixa de 24, pontas redondas e um meio-tom a 34 % para dar volume.

- **Uma fonte só:** `tools/icons/build_bold_icons.py`. Ele gera `ui/theme/AureaBoldIcons.kt` (Android) e `AureaBoldIcons.swift` (iOS) com a mesma geometria. Com `--preview arquivo.png`, gera também uma folha para conferir o desenho. Não edite os arquivos gerados: mude o script e rode de novo.
- **Onde entram (só com `ui_v2` ligada):**
  - **Barra de reprodução:** desfazer, refazer, anterior, play/pausa, seguinte, marcador, copiar e colar, painel.
  - **Fileira de cima do painel:** fechar, velocidade, aparar/dividir/mover/esticar e áudio.
  - **Grade do painel:** Cor e preenchimento (balde), Borda e sombra, Mistura e opacidade, Máscara, Mover e transformar, Motion Sculpt (bola com rastro), cada "Editar" (texto, pontos, desenho, forma, grupo, câmera, luz, partículas, material), Presets (varinha), Efeitos (brilhos), Transição e Desagrupar.
- **Com `ui_v2` desligada:** os ícones de traço fino de antes, sem mudança.
- **Validação:**
  - **Emulador (Pixel 6 API 35, n=1):** barra e painel de uma camada de texto com os ícones novos. `compileBetaKotlin` e `assembleBeta` passaram.
  - **iOS:** não compilado.

## O app todo no estilo encorpado (10/12)

Pedido do dono: todos os ícones do app no estilo da barra e do painel. Agora são 181 ícones próprios, gerados pelo mesmo script e desenhados para o AUREA (nenhum copiado de outro app). Tudo vale só com `ui_v2` ligada; desligada, o app fica como antes.

- **Gerador em partes** (`tools/icons/`):
  - `bold_kit.py`: medidas e caminhos.
  - `bold_core.py`: barra de reprodução e painel da camada.
  - `bold_app.py`: o resto do app, mais o mapa de cada glifo da fonte (e de cada SF Symbol do iOS) para o desenho novo.
  - `build_bold_icons.py`: gera os arquivos. Falha se algum glifo usado pelo app ficar sem desenho.
  - Os desenhos são guardados como texto compacto, porque o Kotlin recusa um método grande demais.
- **Onde troca:**
  - **Glifos da fonte:** todo glifo que passa pelo `CupertinoIcon` (Android) ou pelo `CupertinoGlyph.text` (iOS), e os glifos da timeline nas duas plataformas.
  - **SF Symbols (só iOS):** viram `AureaSymbol`. O símbolo continua definindo o tamanho e a cor vem do `foregroundStyle`, então nenhuma tela muda de medida. O SF Symbol que ficou sem desenho próprio passa a semibold.
  - **Ícones desenhados à mão** (barra de adicionar, ferramentas de edição, máscara, conteúdo e outros): `AureaIconStyle.Line` passa a 2,2 com a v2.
- **Validação:**
  - **Emulador (Pixel 6 API 35, n=1):** conferi a tela inicial, o editor, a timeline, o painel da camada e o de presets. `assembleBeta` passou.
  - **iOS:** não compilado.

## Fluxo de mover do palco, do estudo novo do Alight Motion 5.0.273 (19/12)

Pedido do dono: refazer o estudo com o pacote 5.0.273 que ele mandou e trazer o fluxo de
edição. O estudo está em `AM_fluxo_edicao_5.0.273.md` (código lido pelo REA + gestos gravados
no emulador). A estrutura do editor já era a mesma; a diferença medida estava nos gestos da
prévia.

- **Com camada escolhida, o arrasto é dela.** Comece no vazio ou em cima de outra camada: a
  escolhida anda junto com o dedo. Antes, no vazio não acontecia nada e sobre outra camada o
  gesto trocava a seleção e movia a outra.
- **Com camada escolhida, a pinça é dela** em qualquer ponto da prévia. Antes, fora da camada
  a pinça ampliava a vista. A lupa continua devolvendo a pinça (e o arrasto) à vista.
- **Sem nada escolhido, arrastar sobre uma camada só a escolhe.** O arrasto seguinte move.
- **Mantido de propósito:** tocar em outra camada troca a seleção (no Alight Motion não
  trocou) e a pinça escala a camada no lugar (no Alight Motion ela escala em torno dos dedos
  e a camada foge deles).
- **Onde:** a regra é `StageMath.flowDrag` / `StageMath.flowPinchAnywhere`, igual em
  `StageMath.kt` e no `StageMath` do fim de `PreviewMetalView.swift`; quem chama é `Stage.kt`
  e o `PreviewMetalView.swift`. Só com `ui_v2` ligada. O Aurea PC fica de fora (o ponteiro
  segue o After Effects). Travada ou fora do tempo: vale a regra antiga.

## Linha do tempo idêntica à do Alight Motion 5.0.273 (19/12, 2ª rodada)

Pedido do dono: "tudo deve ser idêntico ao do AM". A bateria mostrou que rolagem, escala,
prazo de segurar, aparar, toque na régua e reordenar já batiam. Mudaram as quatro diferenças
que sobraram (detalhe e medidas em `AM_fluxo_edicao_5.0.273.md`, §9 e §10):

- **Camada nova com 2 s** a partir do cabeçote (texto, forma, nulo, luz, partículas, imagem,
  modelo, texto 3D, imagem 3D), sem passar do fim da composição. É uma opção nova do motor
  (`Engine::set_new_layer_seconds`), ligada pelo Android e pelo iOS com a v2. O Aurea PC não usa.
- **Camada escolhida = só a faixa dela.** O chip da linha do tempo mostra todas de novo.
  Desfaz, com a v2, a mudança da 1.1.6.
- **Inércia ao soltar e pinça ancorada nos dedos** com a v2 ligada, também com a "Animação
  clássica". Desfaz, com a v2, os pedidos da 1.1.6 e de 18/12 (item 9).
- **Ímã desligado por padrão** na Composição com a v2; a opção "Ímã" dos ajustes do projeto
  religa. A Edição e o Aurea PC não mudam.
- **Prazo de segurar o clipe sem a "Animação clássica":** 95 % do toque longo (~380 ms), não
  mais ~220 ms.

Android: compilado, 168 testes de unidade sem falha, quatro casos vistos no emulador.
iOS: escrito, não compilado. Teste do motor escrito, não rodado.

## Move & Transform idêntico ao do Alight Motion 5.0.273 (19/12, 3ª rodada)

O painel já tinha as mesmas peças; mudaram os números e o que a prévia aceita em cada aba
(medidas em `AM_fluxo_edicao_5.0.273.md`, §11). Tudo só com a v2 no toque:

- **Trackpad:** 1 px do dedo = 1 unidade da cena (antes dependia da largura do projeto).
- **Disco de girar:** o botão fica à direita em 0°, como no Alight Motion.
- **Réguas:** Escalar anda 1 px de tamanho por risco de 5 dp e Inclinar 0,1° por risco, com
  ganho constante (o arrasto lento não reduz mais o passo nessas duas réguas).
- **Prévia por aba:** Mover = só arrasto; Escalar = só pinça; Girar e Inclinar = nada.
- **Pinça da camada 2D:** escala em torno do ponto entre os dedos e acompanha os dedos, sem
  giro e sem grudar em 100 %. Isto substitui o "mantido de propósito" da 1ª rodada. Girar
  com dois dedos deixou de existir com a v2 (no Alight Motion não existe); gira-se pelo disco.

Android: compilado, 262 testes sem falha, nove casos vistos no emulador. iOS: escrito, não
compilado.

## Abas do Mover e transformar em coluna de ícones (19/12, 4ª rodada)

Pedido do dono: trocar o desenho. Com a v2 no toque, as abas saem da faixa de cima e viram uma
coluna de ícones à direita, como no Alight Motion (ícones do AUREA, nome mantido na
acessibilidade). Colunas de 60 dp; 46 dp em telas com menos de 400 dp. Só neste painel: os
outros, o tablet deitado, a v1 e o Aurea PC não mudam. Detalhe em `AM_fluxo_edicao_5.0.273.md`, §12.

Android: compilado, 288 testes sem falha, visto em 411 e 360 dp. iOS: escrito, não compilado.

## Corte, reordenação, gravação do dono e símbolos na faixa (19/12, 5ª rodada)

- Dividir leva a metade da direita ao topo da pilha; aparar mantém a seleção.
- Elástico nas pontas, barras finas de rolagem, faixa translúcida ao reordenar, sem parar a reprodução.
- Símbolos de 3D e desfoque no cabeçalho de cada faixa, ▶ no centro, tracinho da tela, botão de batidas.
- Motor: `set_split_to_top`, `set_new_layer_seconds` e `kLayerRowFlagMotionBlur`, com teste de host.

Android: compilado, testes de unidade sem falha, roteiros no emulador. Medidas em
`AM_fluxo_edicao_5.0.273.md`, §13.

## Painéis 3D e Legendas em cartões com réguas (19/12, 6ª rodada)

- Todos os painéis 3D e as Legendas no formato de parâmetros (§14 da especificação).
- Nomes trocados corrigidos nos 8 idiomas: o estilo Neon aparecia como "Destaque" e o Karaokê como "Neon".
- O aviso de "sem legendas" não cita mais a aba "Criar", que não existe.

Android: compilado e conferido no emulador. iOS: todas as rodadas compilaram no GitHub Actions em
19/12 (1.2.4, build 2249); nenhuma tela foi vista em iPhone ou simulador.

## Régua de Escalar mais rápida (19/12, depois da 1.2.4)

O dono achou a régua lenta demais para aumentar e diminuir. Ela deixou o passo fixo de 0,2 px por dp e
voltou a ser proporcional: 0,5 % do lado maior por dp, ¼ disso no arrasto lento, igual nas duas
plataformas. Inclinar não mudou.

Android: compilado, testes de unidade sem falha. No emulador (n = 1, círculo de 324 px): 200 dp rápidos
levam a 645 px (antes, ~40 px a mais), 100 px de tela em 2 s somam 13 px, e um Desfazer volta a 324.
iOS: escrito, não compilado. Não está no build 2249.

## O que continua de fora (e por quê)

- **Auto-rolagem sem mover o playhead:** na Composição a vista é o próprio playhead, que fica fixo no meio. Separar os dois muda a timeline inteira. Está registrado como conflito em `AUREA_gap_report.md` e espera decisão do dono.
- **Teste "playhead monotônico":** depende do item acima.
- **Teste de neutralidade de todos os ~350 efeitos:** precisa definir o ponto neutro de cada efeito e rodar o build do motor com GPU no PC. Fica como tarefa própria.
- **Olho do cabeçalho:** pelo código, a área de toque já tem 36 × 32 dp. Os 24,8 × 21,3 dp medidos são do desenho. A linha tem 32 dp, então 44 dp de altura invadiria a linha vizinha.
- **`effects_inventory.md`:** não escrito.

## Validação

- **Android:** `compileBetaKotlin` passou em todos os itens. `testUiTestUnitTest` passou (`UiV2GesturesTest` e `TimelineOmegaTest`). `assembleBeta` x86_64 gerou o APK, instalado no emulador. Medidas em `measurements.json` → `aurea_v2`.
- **iOS:** nada compilado nem executado. Este PC é Windows. Precisa de Xcode e de um aparelho ou simulador.
- **Aparelho físico:** não testado.
