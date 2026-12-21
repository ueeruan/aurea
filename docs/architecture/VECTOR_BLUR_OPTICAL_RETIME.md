# Retime óptico e Motion Blur por vetores (1.2.0)

Pedido do dono (14/12/2026): tirar o Flow Retime e o Flow Motion Blur do app e
pôr no lugar o equivalente dos plugins de retime por vetores (Twixtor) e de
desfoque por vetores (ReelSmart Motion Blur) que ele usa — "idênticos, poderosos
e leves". Nomes no app: **Retime óptico** (`aurea.time.optical_retime`) e
**Motion Blur por vetores** (`aurea.time.vector_motion_blur`); as marcas só nas
palavras de busca.

## Clean-room

* A especificação veio dos manuais em PDF instalados com os plugins e da lista
  de controles lida nas strings dos binários OFX, com o REA (exports, imports;
  decompilação indisponível neste PC). Saídas brutas e o resumo em
  `build/reference/revision-rsmb-twixtor-20261214/` (`SPEC.md`, `manuals/`,
  `strings/`). Fora do repositório versionado.
* Nada de código, shader, tabela ou modelo dos plugins entra no produto. O
  fluxo óptico é o do motor (DIS + refinamento variacional + oclusão, ver
  `FLOW_RETIME_FILMAGEM_REAL_103.md`); os controles novos são implementação
  própria.
* Os plugins no PC do dono são só **OFX** (Common Files\OFX\Plugins). O After
  Effects não carrega OFX e não há `.aex` deles no disco: o AE não serve de
  oráculo destes dois. Sem um host OFX (Natron, Resolve) instalado, a comparação
  numérica com os plugins não foi feita — ver "Validação".

## Controles

Retime óptico (índices fixos no projeto):

| # | id | Controle | Opções / faixa | Padrão |
|---|---|---|---|---|
| 0 | display | Exibir | Saída com retime / Fonte | Saída |
| 1 | time_remap_mode | Modo de remapear tempo | Velocidade / Número do quadro | Velocidade |
| 2 | speed | Velocidade | −1000…1000 % (digitado ±10000) | 50 % |
| 3 | frame | Número do quadro | 0…10000 (digitado 1e6), fracionário | 0 |
| 4 | tracking | Qualidade do rastreio | Sem vetores / Rascunho / Médio / Alto / Melhor / Neural (IA) | Melhor |
| 5 | frame_interp | Interpolação de quadros | Mais próximo / Mistura / Mistura ponderada pelo movimento | Mistura |
| 6 | warping | Deformação | Inverso / Direto | Inverso |
| 7 | smart_blend | Mistura inteligente | liga/desliga | desligada |
| 8 | motion_sensitivity | Sensibilidade ao movimento | 0…100 | 70 |
| 9 | image_prep | Preparo da imagem | Nenhum / Realçar contraste/borda / Realçar gama (fonte linear) | Nenhum |
| 10 | track_rgba | Rastrear RGB+A | liga/desliga | desligado |
| 11 | motion_blur_comp | Compensar desfoque de movimento | 0…1 (digitado 0…4) | 0 |
| 12 | mark_segments | Fonte: marcar trechos | Corte A/B/C / Sem vetores: mais próximo / Sem vetores: mistura | Corte A |
| 13 | input_fps | Quadros por segundo da entrada | 0 = do clipe | 0 |
| 14, 15 | replace_duplicates, duplicate_sensitivity | Substituir quadros duplicados (extra do Aurea, já existia) | | desligado, 10 % |

Motion Blur por vetores:

| # | id | Controle | Opções / faixa | Padrão |
|---|---|---|---|---|
| 0 | display | Exibir | Fonte com desfoque / Fonte sem desfoque | com desfoque |
| 1 | track_frame | Rastrear | Quadro anterior / Próximo quadro | anterior |
| 2 | image_prep | Preparo da imagem | Nenhum / Realçar gama | Nenhum |
| 3 | track_rgba | Rastrear RGB+A | liga/desliga | desligado |
| 4 | blur_amount | Quantidade de desfoque | 0…1 (digitado −1…4); 0,5 = 180° | 0,5 |
| 5 | sensitivity | Sensibilidade | 0…100 | 70 |
| 6 | quality | Qualidade dos vetores (leveza, do Aurea) | Rascunho / Normal / Alta | Normal |

Fora (sem equivalente no Aurea ainda): máscaras de frente/fundo (FG Matte,
camadas FG1..3), pontos de rastreio, fonte alternativa de rastreio, vídeo 360,
compensação global e cache explícito (o Aurea sempre guarda os vetores do par).

## Comportamento (Renderer.cpp `video_flow_fx` e shaders `video/flow_*`)

* **Velocidade** integra a curva dentro da camada (como antes) e agora aceita
  negativo: volta no tempo a partir de onde está, nunca antes do quadro 0.
  **Número do quadro** pede o quadro da fonte (na taxa da entrada, se dada).
  **Exibir › Fonte** desliga o retime (é onde se animam as marcas).
* **Qualidade do rastreio** → qualidade interna e base da pirâmide: Rascunho
  192 px, Médio 256 (Rápida de antes), Alto 384 (Boa), Melhor 384 com mais
  iterações (Melhor), Neural = rede RIFE (pago no AureaHyper, mesma regra).
* **Interpolação** (`flow_warp.frag`, `ctl.x`): Mistura = peso pela distância
  no tempo; Mais próximo = só o quadro mais próximo deformado (o outro lado só
  onde ele falha); Ponderada = pesos t² (o quadro criado puxa para o real mais
  próximo, sem "pulsar" de foco).
* **Deformação Direto** confia nos vetores (sem fantasma) e liga a mistura
  inteligente; **Mistura inteligente** recusa origem a menos de 2 px da borda
  (o que entra/sai do quadro na panorâmica não estica).
* **Sensibilidade** (0…100) → alcance máximo do vetor em px do nível base:
  0,5 + 54·s^1,5 (70 = 32 px, o teto de antes; 100 = sem limite). No retime o
  vetor é cortado nesse alcance; no desfoque, o rastro. **0** = nenhum pixel
  anda: o retime vira a mistura sem vetores e o desfoque devolve a fonte (como
  os plugins medidos no host OFX, ver "Comparação com os plugins").
* **Preparo da imagem / RGB+A** (`flow_luma.frag`, z): curva perceptual de
  sempre, + curva S de contraste, ou + gama 1/2,2 para fonte linear; RGB+A mistura
  o alfa na luminância do rastreio. Entram na chave do cache de vetores.
* **Compensar desfoque**: ao acelerar (velocidade v > 1) acrescenta comp·(v−1)
  quadros da fonte de obturador; ao desacelerar, tira (desfoque negativo).
* **Marcar trechos**: a marca de cada quadro da fonte é lida no instante local
  igual ao quadro (com Exibir › Fonte); quadros de marcas diferentes nunca se
  misturam (o mais próximo); "Sem vetores" vale para o trecho.
* **Motion Blur por vetores**: quantidade = fração do quadro que o obturador
  cobre. **Quadro anterior** usa o par anterior → atual e lê o campo BA
  (`flow_vblur.frag`, `limits.w`); no primeiro quadro do clipe, o próximo.
  **Negativa** tira desfoque (o rastro subtraído: realce ao longo do movimento).

## Projetos antigos

`src/effects/builtin/FlowTimeMigrate.cpp`, chamado ao ler a camada
(Serialization.cpp), ao colar e no pedido de adicionar efeito com a chave antiga
(Engine.cpp). Mesmo id e posição; parâmetros e trilhas vão para os
equivalentes (tabela no topo do arquivo). Testes em `tests/test_flow_time_migrate.cpp`.

## Validação

Ver a seção de medidas no fim deste arquivo (preenchida com os números do host
e do aparelho, separados por implementação, compilação e execução).

## Medidas (14/12/2026)

### Implementação

Motor (C++ e GLSL compartilhados): `FlowTimeEffects.cpp`, `FlowTimeMigrate.cpp`,
`Renderer.cpp` (`video_flow_fx`, `flow_retime_timeline`, `flow_interpolate`,
`flow_vector_blur`, `video_flow`), `shaders/video/flow_warp.frag`,
`flow_vblur.frag`, `flow_luma.frag`. Android/PC (Kotlin compartilhado) e iOS
(Swift): nomes, descrições, tabelas de tradução por identidade (8 línguas),
dicas e parâmetros principais.

### Compilação

* Host (Windows, MSVC + Vulkan): `aurea_tests` compila.
* Android: `:app:compileDebugKotlin -PaureaAbi=arm64-v8a` passa.
* PC: `desktop compileKotlin` falha só em `home/LoopingAssetVideo.kt` e
  `editor/GizmoStage.kt` (APIs do Android usadas por trabalho de outras sessões,
  commits f0c434eb2 e e62a2f294); nenhum erro nos arquivos deste trabalho.
* iOS: só no CI; aqui `tools/_ios_check.py textos` e `tipos` sem problemas.

### Testes do motor no host (Vulkan)

| Suíte | Resultado |
|---|---|
| FlowTimeMigrate (padrões = registro, conversão de parâmetros e trilhas, arquivo salvo reabre convertido) | 3/3 |
| FlowTimeGpu (velocidade, negativo, número do quadro, fps da entrada, Exibir › Fonte, interpolações, sensibilidade, corte marcado; desfoque anterior/próximo, forte, sensibilidade, negativo, fonte) | 4/4 |
| FlowQualityGpu (cenas de retime e desfoque com verdade analítica, compensação ao acelerar, corte de cena) | 4/4 |
| FlowRetimeGpu (substituir duplicados), Distort045, I18n (0 texto sem inglês), Hyper (Neural pago) | ok |
| Falhas já existentes antes (iguais no build anterior): EnhanceGpu `pt > ps + 1.0`, HyperGpu:335, HyperAdaptive (5), AeImport "Looks" | — |

Retime 25 % (textura em panorâmica, erro médio em níveis de 8 bits): vetores
0,31 / mais próximo 0,33 / ponderada 0,31 / Direto 0,31 / mistura sem vetores
5,25; Sensibilidade 0 = 5,25 (vira a mistura comum, como no manual).

### Qualidade e custo em 1080p (cenas sintéticas de filmagem real, host)

PSNR (dB) só na região que se move; custo = menor de 9 quadros SEM o cache de
vetores (cada quadro calcula o par inteiro: o pior caso, como numa exportação
de câmera lenta forte). GPU do host compartilhada com o emulador de outra sessão:
os tempos variam bastante.

| Método | membro | rosto | desfoque na fonte | braço ocluindo | jogo + HUD | média | SSIM | ms/quadro (mediana, faixa) |
|---|---|---|---|---|---|---|---|---|
| mais próximo (sem vetores) | 17,07 | 20,60 | 25,40 | 17,54 | 21,64 | 20,45 | 0,871 | 3,3 (2,8–3,5) |
| mistura (sem vetores) | 18,54 | 21,95 | 26,45 | 18,96 | 22,16 | 21,61 | 0,895 | 5,6 (3,1–13,0) |
| Rascunho | 26,90 | 35,25 | 30,92 | 26,62 | 36,05 | 31,15 | 0,977 | 6,1 (5,3–6,2) |
| Médio | 28,83 | 35,29 | 31,40 | 26,44 | 38,74 | 32,14 | 0,977 | 5,6 (5,0–6,1) |
| Alto | 30,21 | 36,39 | 30,70 | 26,03 | 39,00 | 32,47 | 0,977 | 6,5 (6,2–8,6) |
| Melhor | 30,25 | 36,34 | 31,12 | 25,93 | 39,01 | 32,53 | 0,977 | 7,0 (6,8–13,7) |
| Melhor + mais próximo | 30,03 | 35,97 | 30,40 | 25,09 | 38,27 | 31,95 | 0,966 | 7,1 (6,3–9,1) |
| Melhor + ponderada | 30,41 | 36,23 | 31,10 | 25,82 | 38,86 | 32,48 | 0,974 | 7,2 (6,1–9,2) |
| Motion Blur por vetores, Rascunho | | | | | | | | 7,1 (6,1–44,1) |
| Motion Blur por vetores, Normal | | | | | | | | 31,3 (6,7–60,5) |
| Motion Blur por vetores, Alta | | | | | | | | 31,2 (27,4–94,2) |

Tabela bruta: `build/reference/revision-rsmb-twixtor-20261214/live_1080p.tsv`.
Com o cache (reprodução e exportação a velocidade normal) cada par é calculado
uma vez para vários quadros. Leveza: base da pirâmide 192–384 px (nunca a
resolução cheia), dois slots de cache por camada com orçamento global, a
prévia cai para mistura quando o aparelho está em estado crítico, e o desfoque
usa amostras proporcionais ao rastro de cada pixel (mínimo 12, máximo 64).

### Comparação com os plugins (oráculo)

**Feita em 14/12/2026 com os plugins reais no Natron.** O AE não carrega OFX;
com a autorização do dono foi baixado o Natron 2.5.0 portátil (zip oficial do
GitHub, sha256 `CAED0B64…C517`, em `build/reference/natron/app`, sem
instalador). O Natron carrega `com.revisionfx.Twixtor` (Twixtor 8.0.6) e
`com.revisionfx.RSMB` (RSMB Pro 6.6.1) e os renderiza sem marca d'água; o
TwixtorPRO e o MotionVectorsCreate não carregam nele (o Twixtor comum tem
todos os controles medidos aqui). Nada dos plugins entra no produto: só
imagens de saída, em `build/reference/plugin-oracle-20261214/`.

Código medido: o de dd4a60f2f mais o ajuste da Sensibilidade 0 (abaixo), antes
da "deformação pura" (`FlowControls::pure`) que estava entrando no Inverso em
paralelo. O retime com vetores deve ser medido de novo com o mesmo oráculo
depois dela (passos 1 e 3; os renders dos plugins já estão prontos).

Como foi medido:

1. `tests/test_flow_plugin_oracle.cpp` (`AUREA_FLOW_ORACLE=<pasta>
   aurea_tests FlowPluginOracle`, fora do CI) grava em 1080p as 8 cenas
   sintéticas — as 5 de filmagem real (`LiveKind`) e 3 do disco texturizado
   (`HeroScene`: grande, pequeno-rápido, panorâmica de 90 px/quadro) — como
   o motor as vê (4:2:0 e ruído do sensor, quadros 0..11), a saída do Aurea em
   cada configuração, a verdade analítica e a máscara do que anda, e um
   `manifest.tsv` com os parâmetros de cada quadro.
2. `build/reference/natron/scripts/render_oracle.py` (NatronRenderer `-t`)
   renderiza os plugins com os mesmos parâmetros e a mesma fonte PNG.
   Rastreio = Best (o padrão do OFX no Natron é a rede "DNN"), Speed % no modo
   Speed, Input Start Frame 0. Dois jeitos de cor: **raw** (o plugin recebe
   R'G'B' com gama, como num projeto 8 bits não linear do AE, Image Prep = None)
   e **linear** (sRGB → linear, Image Prep = Gamma Enhance, o padrão do plugin
   num host linear).
3. `compare_oracle.py` e `summarize_oracle.py`: PSNR do quadro inteiro, PSNR só
   onde a cena anda (PSNR-mov) e SSIM da luminância, margem de 8 px; Aurea ×
   plugin e cada um × verdade. Tabelas brutas: `compare_ofx.tsv`,
   `compare_ofx-linear.tsv`, `summary_ofx*.md`.

Uma variação por vez a partir do padrão (retime 50 %, Best/Melhor, Mistura,
Inverso, Sensibilidade 70; desfoque 0,5, Quadro anterior, 70). Quadros do retime:
fonte 4,5 e 5,5 (25 %: 4,25/4,5/4,75; 200 %: 4 e 6); desfoque: quadros 4 e 5.
Média das 8 cenas (248 quadros por jeito de cor), depois do ajuste da
Sensibilidade 0 (abaixo):

| Configuração | Aurea × plugin PSNR (dB) | PSNR-mov | SSIM | × verdade PSNR-mov: Aurea | plugin |
|---|---|---|---|---|---|
| Retime padrão (50 %) | 36,70 | 30,35 | 0,9801 | **30,57** | 28,40 |
| Sem vetores (mistura) | 54,27 | 54,35 | 0,9978 | 19,72 | 19,71 |
| Velocidade 25 % | 37,32 | 31,11 | 0,9816 | **31,64** | 29,19 |
| Velocidade 200 % | idêntico | idêntico | 1,0000 | 39,33 | 39,33 |
| Interpolação Mais próximo | 31,70 | 26,13 | 0,9144 | **29,18** | 26,50 |
| Interpolação Ponderada | 35,96 | 29,38 | 0,9779 | **30,57** | 28,00 |
| Deformação Direto | 37,31 | 31,28 | 0,9801 | **30,56** | 28,92 |
| Sensibilidade 0 | 54,27 | 54,35 | 0,9978 | 19,72 | 19,71 |
| Sensibilidade 100 | 36,69 | 30,35 | 0,9801 | **30,53** | 28,41 |
| Desfoque padrão (0,5) | 42,90 | 37,09 | 0,9912 | 36,98 | 37,13 |
| Desfoque 0,25 | 44,44 | 39,37 | 0,9901 | 39,05 | 38,86 |
| Desfoque 1,0 | 40,72 | 34,33 | 0,9900 | 34,13 | 34,19 |
| Desfoque Sensibilidade 0 | idêntico | idêntico | 1,0000 | 28,29 | 28,29 |
| Desfoque Sensibilidade 100 | 42,85 | 37,05 | 0,9912 | 36,98 | 37,14 |
| Desfoque Próximo quadro | 43,22 | 37,63 | 0,9913 | **37,24** | 36,78 |

Por cena, PSNR-mov contra a verdade (Aurea / plugin), jeito linear:

| Cena | Retime padrão | Retime Direto | Desfoque 0,5 | Desfoque 1,0 |
|---|---|---|---|---|
| membro articulado | **28,24** / 19,41 | **28,24** / 19,17 | **33,97** / 27,65 | **31,53** / 24,32 |
| rosto girando | **34,24** / 33,59 | 34,27 / **35,17** | 37,52 / 37,42 | 35,48 / **39,28** |
| desfoque na fonte | **30,18** / 29,63 | **30,17** / 29,12 | 37,18 / **38,28** | 31,55 / 31,70 |
| braço ocluindo | **24,20** / 23,90 | 24,20 / **24,88** | 32,91 / **33,94** | **29,65** / 29,25 |
| jogo + HUD | **37,48** / 36,40 | **37,45** / 36,62 | 42,28 / **44,55** | 40,54 / **42,09** |
| disco grande | **34,07** / 32,00 | 34,06 / 34,13 | 39,60 / **41,63** | 36,63 / **39,04** |
| disco pequeno rápido | 29,56 / **29,98** | 29,55 / **30,07** | 36,85 / **37,51** | 34,35 / **35,01** |
| panorâmica 90 px | **26,60** / 22,32 | **26,55** / 22,21 | 35,51 / **36,07** | **33,28** / 32,84 |

Diferenças e o que foi feito:

* **Mecânica igual.** Velocidade, mapeamento do tempo (200 % = os mesmos
  quadros, bit a bit), mistura sem vetores (54 dB = só a quantização de 8 bits)
  e Sensibilidade 0 coincidem com o plugin.
* **Espaço da mistura** (jeito raw): o plugin mistura os valores que o host
  entrega; o Aurea mistura em luz linear (o pipeline dele). Com a fonte em
  R'G'B' a mistura sem vetores cai para 33,2 dB Aurea × plugin (cada um bate
  57 dB com a fórmula do próprio espaço). É a configuração de cor do host, não
  o algoritmo: com o host linear a diferença some. **Sem ajuste**: o Aurea segue
  linear em tudo (a mistura em luz linear é a do obturador de verdade).
* **Sensibilidade 0 — ajustado.** No plugin é exatamente a mistura sem vetores
  (retime) e exatamente a fonte (desfoque); no Aurea sobrava 0,5 px de alcance
  (retime 25,9 dB Aurea × plugin no membro; desfoque 38 dB). Agora
  `video_flow_fx` (Renderer.cpp) trata Sensibilidade < 0,5 como sem vetores no
  retime e pula o desfoque: idêntico ao plugin nos dois.
* **Retime com vetores**: Aurea × plugin ≈ 30 dB na região que anda; o Aurea
  fica mais perto da verdade na média (30,6 contra 28,4 dB). As diferenças grandes
  são onde o plugin falha: braço articulado girando sobre um painel de mesma
  luminância (fantasma no antebraço, 28,2 contra 19,4 dB) e a panorâmica de
  90 px/quadro (no limite de ~5 % da largura que o manual dá como alcance
  confiável; 26,6 contra 22,3). Não se piora o Aurea para imitar falha.
* **Deformação Direto**: no plugin ganha até 1,6–2,1 dB sobre o Inverso (rosto,
  disco grande); no Aurea muda < 0,1 dB (continua sendo deformação inversa com
  outra mistura). O Aurea com Direto ainda fica à frente na média (30,6 contra
  28,9), mas o controle quase não age — fica como próximo passo.
* **Desfoque**: empatado na média (37,0 contra 37,1 dB no padrão; 34,1 contra
  34,2 em 1,0). O plugin vence por 2–4 dB com rastro longo em objeto rígido
  texturizado (disco grande, rosto, HUD): no interior do disco, 1,0 = 46 px de
  rastro, o plugin dá 44,3 dB e o Aurea 36,3. O erro do Aurea ali são manchas de
  30–60 px: o campo de vetores oscila 1–2 px dentro do objeto, e o rastro longo
  amplia. Testado e descartado (não mudou nada medível): uma amostra por px da
  imagem em vez do nível base (+0,2 dB) e o vetor próprio pela média 3×3
  (+0,07 dB). Qualidade Alta ajuda a rotação (rosto 1,0: +1,9 dB), não o disco.
  O Aurea vence no membro articulado (+6 a +7 dB) e empata no resto.
  A correção é no estimador (campo mais liso por objeto), trabalho à parte.

### Aparelho

Ver o registro da validação no emulador abaixo (quando feita).

### Aparelho (emulator-5554, APK Beta x86_64, 14/12)

Instalado com `adb install -r`, projeto novo com um vídeo do próprio aparelho.
A busca "twixtor" acha o Retime óptico (em inglês "Optical Retime") e "rsmb" acha
o Motion Blur por vetores ("Vector Motion Blur"), com descrição, dicas e
controles; "Número do quadro" fica desativado no modo Velocidade; a reprodução
com os dois efeitos rodou sem travar e sem crash no logcat. Defeito achado e
corrigido (dd4a60f2f): a quantidade aparecia "50,00%"; agora 0,50 como nos
plugins. Prints: `build/reference/revision-rsmb-twixtor-20261214/emu_*.png`.

### Bateria do oráculo (pronta; espera os plugins no AE)

`build/reference/revision-rsmb-twixtor-20261214/oracle/`:

1. `make_clips.py` — 6 clipes cinza 640×360×48 a 30 qps (panorâmica, objeto
   rápido, rotação, oclusão, corte de cena, fundo parado com HUD), PNG para o
   AE e `.raw` com os mesmos pixels para o Aurea.
2. `cases.py` → `matrix.json` — 132 casos / 399 quadros: cada parâmetro dos
   dois efeitos em vários valores, um de cada vez a partir do padrão, nos 6 clipes.
3. Aurea: `AUREA_VECTOR_ORACLE=<matrix.json> aurea_tests VectorOracleMatrix`
   (`tests/VectorOracleGpu.inl`) → `aurea/<caso>_<quadro>.png`.
4. AE: `ae_oracle.jsx` (VO.setup, VO.findEffects, VO.dump, VO.runBatch) →
   `ae/`; `resolve_ae.py` liga as chaves semânticas aos índices reais do dump.
5. `compare.py` → `results.tsv` e `results.md` (PSNR/SSIM por parâmetro, valor e
   clipe; tolerância padrão PSNR ≥ 35 dB em todo quadro).

Sem o AE, contra a verdade física (média de 64 instantes no obturador,
`truth_blur.py`, quadro 20, PSNR do quadro inteiro): Motion Blur por vetores
44,3–56,6 dB (objeto rápido 0,5: 48,5 dB contra 41,4 dB sem desfoque; oclusão 1,0:
45,2 contra 36,3).

## 1.2.4 — leveza da deformação Inverso e reprodução (item 9 do Discord, 20/12/2026)

* **Custo**: a deformação Inverso (padrão, aprovada em 14/12) refazia a média
  3×3 dos vetores (`smooth_flow`) a cada passo do ponto fixo, por pixel do
  vídeo: ~150 leituras do campo por pixel. Agora a média sai num passe só na
  grade do campo (`flow_warp.frag`, `image.w = 3`, passe `flow-media`) e a
  deformação lê a média pronta (`ctl.w ≥ 300`, em `u_tileF`, bilinear). Os passes
  de blocos (só usados pelo Direto) não rodam no Inverso. Mesmo desenho: PSNR do
  quadro novo × antigo 54,9 dB (export) e 56,8 dB (prévia parada); qualidade
  contra a verdade (FlowLiveActionGpu, "melhor-inverso") igual em ±0,03 dB.
* **Prévia tocando**: a 1.2.0.1 tirava a média ao tocar (raio 0) por custo, e
  os "cacos" que o dono reprovou voltavam só na reprodução. Com o passe único a
  média custa o mesmo: tocando usa o raio aprovado (4).
* **Reprodução com o par atrasado** (`prepare`, `pairWaitMarks_`): com desfoque
  vetorial, o quadro A cru (nítido) não vai mais para a tela no meio dos
  borrados — a tela repete o último completo, como faz com o vídeo sem efeito.
  No Rastrear › Quadro anterior, o quadro mostrado sem o B continua sendo o A
  exato (antes ia o "mais próximo" do cache, que podia ser outro quadro).
* `AUREA_FLOW_124_OFF=1` volta às regras da 1.2.3 (só para medir).
  `tests/FlowCost124Gpu.inl` (`AUREA_FLOW_COST=1`) mede export, prévia parada e
  prévia tocando (`AUREA_FLOW_AS_PLAYING`); números em `build/agents/RESULT_F.md`.
* **Motion blur em meia resolução só na prévia tocando** (aprovado pelo dono em
  20/12): `flow_vector_blur(..., half)` — desfoque num alvo de ½ e montagem no
  mesmo shader (`flow_vblur.frag`, `extra.x = 1`: original onde nada anda,
  detalhe fino de volta onde o próprio pixel não anda). Vale para o Motion Blur
  por vetores e o desfoque vetorial da camada; o motion blur por amostras (2D/3D)
  não passa por aqui. Prévia parada e export: idênticos (PSNR 99 dB). Tocando:
  o passe de desfoque cai ~47 % no host; meia × inteira ~43–44 dB.
  `AUREA_FLOW_HALF_BLUR_OFF=1` desliga (só medida).
