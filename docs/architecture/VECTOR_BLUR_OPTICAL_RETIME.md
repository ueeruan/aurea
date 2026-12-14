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
  vetor é cortado nesse alcance; no desfoque, o rastro.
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

**Não feita.** Os plugins do dono são só OFX e o After Effects não os carrega;
não há host OFX instalado. Sem uma renderização dos plugins, não há como afirmar
"resultado visual igual dentro de uma tolerância" — o que está comprovado é: os
mesmos controles e padrões dos manuais, e a qualidade contra a verdade analítica
acima. Para medir: instalar um host OFX (Natron, livre) ou as versões AE dos
plugins, renderizar as cenas de `tests/SyntheticVideo.hpp` exportadas e comparar
PSNR/SSIM por quadro e por parâmetro.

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
