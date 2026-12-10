# Alight Motion — spec comportamental medida (Fase 2)

Medido em 10/12/2026 no Alight Motion **5.0.273 da Play Store**, num emulador **Pixel 6, Android 15, 1080×2400, 420 dpi** (2,625 px/dp), **sem rede**. O AUREA v1 (1.1.6, build 2242, debug x86_64) foi medido no mesmo emulador, no modo **Composição**, com um projeto equivalente (P40: 9:16, 1080×1920, 30 qps, 40 camadas).

**Como foi medido.** O toque foi injetado pelo console do emulador (multitoque). Os limites dos elementos vieram do uiautomator. A tela foi gravada com `screenrecord` a 540×1200 (~25–30 qps, só quando a tela muda), e o relógio foi lido por OCR. Os hápticos vieram de `dumpsys vibrator_manager`. Os números estão em `measurements.json`.

**O que estes números não dizem:**
- O **frame time do emulador não vale** como medida de fluidez. As latências incluem ~16–40 ms de captura e servem para comparar os dois apps entre si, não como valor absoluto.
- Os **efeitos do AM não desenham** no preview do emulador. E5 ficou inconclusivo e E6 não foi feito; os dois estão registrados como desconhecidos no REA.
- **Sala limpa:** nada do AM foi decompilado, instrumentado ou copiado. Só o comportamento visível foi observado. As capturas citadas abaixo ficam em `docs/rea/captures/`, são internas e estão no `.gitignore`.

Cada seção traz: o comportamento do AM, os números (mediana / p90 / n), a linha da v1 e a captura de referência.

---

## Timeline

### T1 — Rolagem e fling horizontal
- **AM:** a folga do toque é de 20–23 px. O arrasto segue o dedo a 0,92 e a régua anda junto. O fling tem inércia: depois de soltar, percorre **1775 px** (p90 2142) em **934 ms** (p90 1057), com decaimento exponencial τ = **156 ms** (p90 173); n=5.
- **v1:** **não há inércia horizontal.** Num fling de 500 px o conteúdo andou ~431 px e parou ao soltar (n=3).
- Capturas: `am_T1_fling*`, `av1_T1_fling*`.

### T2 — Trava de eixo
- **AM:** vale a direção dominante, com limiar de ~45°; o outro eixo fica parado (n=10).
- **v1 (Composição):** também trava, com limiar entre 45° e 55° (7 ângulos, n=1 cada). A tabela estática do modo Edição diz que lá não há trava.
- Capturas: `am_T2_a*`.

### T3 — Pinça
- **AM:** o zoom é **ancorado no ponto focal**. Sob x=800 o tempo foi de 1,00 s para 0,96 s numa pinça de ~2,4×. O zoom é contínuo, de ~1 px/s até mais de 580 px por quadro.
- **v1:** **sem âncora.** Sob x=800 o tempo foi de 2,943 s para 2,337 s numa pinça de 3× (n=1). Também é contínuo (6,9 a 3000 px/s).
- Capturas: `am_T3_*`, `av1_T3_*`.

### T4 — Scrub do playhead
- **AM:** o preview acompanha pulando quadros (~25% das mudanças de tempo). O primeiro atraso é de **57 ms** (18–124; n=5). O preview assenta **304 ms** depois da última mudança do relógio (156–414; n=5).
- **v1:** o primeiro atraso é de **28 ms** (p90 92; n=5), e 65% das mudanças de tempo vêm com mudança no preview no mesmo quadro. Durante o scrub o preview fica em baixa resolução, e o quadro nítido chega **723 ms** depois de soltar (p90 761; n=5).
- Capturas: `am_T4_*`, `av1_T4_scrub*`.

### T5 — Selecionar camada
- **AM:** do toque ao painel, **68 ms** (p90 112; n=5, inclui 60 ms do toque). A área de toque é a linha inteira de 74 px (28,2 dp), espaços incluídos. A timeline recolhe para 1 linha e o preview não muda de tamanho.
- **v1:** **153 ms** (p90 195; n=4). O passo das linhas é de 32 dp. O painel ocupa a parte de baixo, a timeline mostra ~1,5 linha e o preview mantém o tamanho no painel de ferramentas.
- Capturas: `am_T5_*`, `av1_T5*`.

### T6 — Mover um clipe
- **AM:**
  - É preciso **segurar 200–225 ms**; arrastar sem segurar rola a timeline.
  - O clipe segue 1:1 em passos de quadro inteiro, e uma marca verde na régua acompanha a borda.
  - **Sem** encaixe no playhead, **sem** háptico e **sem** auto-rolagem na borda.
- **v1:**
  - É preciso **segurar 350–400 ms** (n=6). Ao pegar, há HEAVY_CLICK, contorno branco, balão "Start … Offset +…" e linha azul de encaixe.
  - Encaixa nos keyframes de outras camadas, captando a ~30 px, com TICK a cada encaixe.
  - **Não encaixa no playhead** (n=7, até 2,5 dp).
  - Tem auto-rolagem na borda (~900 px/s, estimada); depois dela o playhead salta para o novo meio.
- Capturas: `am_T6_*`, `av1_T6_*`.

### T7 — Aparar
- **AM:** a alça é desenhada com **30×23 dp**, e a área de toque tem a mesma largura (12 px fora já rola). Não precisa segurar. Durante o arrasto, um balão acima da timeline mostra Início/Fim/Duração/In/Out/Mudança.
- **v1 (Composição):**
  - **Nenhum arrasto de borda apara**: de −15 a +11 dp da borda, com e sem painel, todos rolaram.
  - Não há alça desenhada. Segurar e arrastar na borda move o clipe inteiro.
  - Aparar só funciona pelos botões "Trim the start/end at the playhead" (1 toque).
  - O código tem alças TRIM_START/TRIM_END: está registrado como desconhecido no REA.
- Capturas: `am_T7_*`, `av1_T7_*`.

### T8 — Toque longo
- **AM:** no playhead, depois de 400–450 ms, abre "Set thumbnail frame" com HEAVY_CLICK. Num clipe não faz nada.
- **v1:**
  - No clipe, pega o clipe (HEAVY_CLICK).
  - Na régua ou no relógio, nada.
  - No cabeçalho da linha, entra em multisseleção, com barra azul (agrupar, grupo de máscara, excluir, vincular, apagar, mais) e HEAVY_CLICK.
- Capturas: `am_T8_*`, `av1_T8_*`.

### T9 — Reordenar camadas
- **AM:** pela alça ≡ à direita, segurando 200–400 ms; sem segurar, rola a lista. A linha flutua em destaque e as vizinhas abrem espaço. Sem háptico.
- **v1:** o mesmo desenho de interação, segurando ~450 ms. Arrastar sem segurar não reordena. Os hápticos são HEAVY_CLICK ao pegar, TICK por linha cruzada e CLICK ao soltar.
- Capturas: `am_T9_*`, `av1_T9_*`.

### T10 — Keyframes na timeline
- **AM:** os keyframes de todos os parâmetros aparecem **na barra do clipe selecionado**. O losango tem 9,1×13,7 dp. Tocar no losango **não** move o playhead.
- **v1:** os keyframes aparecem em **todas as camadas** (as não selecionadas, apagadas e menores). O losango tem 9,1×14,5 dp. Tocar **salta o playhead** para o keyframe e o seleciona. O caminho de movimento aparece no preview.
- Capturas: `am_T10_tapkf*`, `av1_T10_tapkf*`.

### T11 — Reprodução
- **AM:** o relógio muda a cada **69 ms** (p90 172; n=40). Anda **0,891** segundo de mídia por segundo real (no emulador). A timeline rola contínua, com o playhead fixo no centro.
- **v1:** **70 ms** (p90 129; n=61), **0,993** s/s, rolagem contínua e 0 retrocessos.
- Capturas: `am_T11_play*`, `av1_T11_play*`.

### T12 — Aparência dos clipes
- **AM:**
  - O áudio tem forma de onda; o vídeo, tira de miniaturas; a imagem, miniatura repetida.
  - O texto é laranja e as formas, azul ou verde-água.
  - O rótulo fica dentro do clipe e **não é fixo**.
  - A camada oculta aparece esmaecida, e há miniatura no cabeçalho.
- **v1:**
  - O áudio é verde-água com onda branca; o vídeo tem miniaturas e onda; a imagem, miniatura repetida.
  - O texto é ocre, com ícone T; as formas são verdes, com ponto.
  - O rótulo também não é fixo, com corte no meio ("P…n").
  - A camada oculta mostra o olho riscado, mas o clipe **não** é esmaecido.
  - A lista vertical tem inércia: o movimento continua ~846 ms depois de soltar (n=6).
- Capturas: `av1_T12_*`.

## Painéis

### P1 — Da camada ao primeiro parâmetro
- **AM:** 2 toques. O painel tem 525 px (**21,9%** da tela). A timeline recolhe para a linha da camada e o **preview não muda de tamanho**.
- **v1:** 2 toques (camada → "Move and transform"). O painel ocupa **40%** (1372–2337 px), o **preview encolhe** (238–1030) e da timeline sobram a régua e uma linha. O painel de ferramentas da camada ocupa 21,7%.
- Capturas: `am_P1_*`, `av1_P1_move*`.

### P2 — Trocar de parâmetro
- **AM:** ícones verticais à direita (posição, rotação, escala, inclinação), 1 toque.
- **v1:** abas Move/Rotate/Scale/Skew, 1 toque.

### P3 — Sensibilidade
- **AM:** o trackpad é relativo, ~0,9 unidade/px (≈ 2,4/dp), sem aceleração. A régua de efeito é relativa e invertida, com ~0,001/dp. Tocar não pula o valor.
- **v1:**
  - O trackpad é relativo, **~1,14 unidade/px** depois de ~19 px de folga, sem aceleração (50–600 px, n=3 cada). O modo Fine dá 0,26/px.
  - Não pula ao tocar e não vaza para o outro eixo.
  - A régua de efeito é relativa e invertida (~0,06 px de raio por px de dedo) e não pula ao tocar.

### P4 — O número do valor
- **AM:** arrastar sobre o número não muda nada. Tocar abre um teclado numérico próprio (X/Y/Z, ±, ✓).
- **v1:** arrastar muda o valor (+211 em 200 px). Tocar abre um **diálogo de calculadora** ("Position X", unidade, "Becomes…", operadores, Cancel/OK); o teclado do sistema não abre.
- Capturas: `am_P4_tap*`, `av1_P4_*`.

### P5 — Keyframe
- **AM:** o botão ◆ é fixo na coluna esquerda (59,8×50,3 dp): vazio com + fora do keyframe, cheio sobre ele. Editar fora de um keyframe cria um automaticamente quando a propriedade já está animada. Não há anterior/próximo no painel.
- **v1:** o ◆ também é fixo no trilho, com estado ("Mark a keyframe here" / "Remove the keyframe from here"), e tem o mesmo keyframe automático. Há um botão "Auto-Key: On" no editor de curva.

### P6 — Editor de curva
- **AM:** abre pelo botão de curva na coluna. Tem 4 curvas prontas mais bezier, bounce e steps, e 2 alças. **O play anda normalmente** (0 retrocessos em 49 amostras).
- **v1:**
  - Abre pelo trilho, num painel de 21,7%, e o preview volta ao tamanho cheio.
  - Prontas: Linear, Ease in, Ease out, Ease in and out, e as famílias Curves, Bounces and waves, Bounce loops, Steps e Free.
  - Tem alças, segmento anterior/próximo, texto cubic-bezier e inverter.
  - Play com o editor aberto: **0 retrocessos em 144 amostras.** A hipótese 6 (o playhead vai e volta) **não se reproduziu** no emulador.

### P7 — Cor
- **AM:** paleta de 14 cores, hex com %, conta-gotas e mini seletor no painel; o seletor completo é de tela cheia. Do toque na cor ao preview: **79 ms** (p90 103; n=6).
- **v1:** abas No fill/Color/Gradient, 7 círculos, grade de 14 cores, hex, conta-gotas, Fine picker e More colors. O preview muda **no mesmo quadro** da paleta: **0 ms** (n=7; mínimo −72).

### P8 — Edição direta no preview
- **AM:** arrastar move o objeto 1:1 e as alças somem durante o arrasto. **Não encaixa no centro** e não há guias.
- **v1:** arrastar move o objeto 1:1. A caixa de seleção fica visível e um HUD ao vivo mostra X/Y/Escala/Rotação. O preview fica em baixa resolução durante o arrasto. **Encaixa no centro** (540/960), sem háptico.

### P9 — Fechar
- **AM:** seta ← no topo e na coluna; tocar no preview vazio fecha e tira a seleção; nenhum diálogo modal.
- **v1:** voltar no topo e "Back to the tools" no trilho; tocar no preview vazio fecha e tira a seleção (n=1). **Deslizar o painel para baixo não fecha**, e o voltar do sistema sai do projeto.

### P10 — Desfazer depois de um slider
- **AM:** 1 toque desfaz o gesto inteiro (n=4).
- **v1:** 1 toque desfaz o gesto inteiro, e refazer funciona.

## Efeitos

### E1 — Adicionar efeito
- **AM:** **6 toques** pelo catálogo (camada, Effects, Add Effect, categoria, efeito, Standard Settings), ou 4 pelos recentes. O catálogo é de tela cheia, com 3 destaques que mudam com o tipo de camada, recentes, 12 categorias, busca, favoritos e cadeado nos premium.
- **v1:**
  - **5 toques** até adicionar (camada, Effects, Add effect, categoria, +) e **6** até os parâmetros; pela busca, 5 toques mais a digitação.
  - "Effect browser" de tela cheia com:
    - abas Effects/Plugins;
    - "My categories" e "New category";
    - 13 categorias com contagem;
    - busca;
    - uma linha por efeito, com miniatura renderizada, descrição, + e ⋯;
    - cadeado nos pagos, que abre uma tela de recurso pago com Close.
  - Numa segunda visita, **as categorias mudaram de posição**: o toque na mesma altura abriu outra categoria.

### E2 — Depois de adicionar
- **AM:** volta ao editor **com os parâmetros do efeito abertos**. Do catálogo ao editor: 4,7 s no emulador (n=1, inclui fechar a atividade).
- **v1:** volta ao painel de efeitos **com o efeito recolhido** na pilha, e é preciso mais 1 toque para ver os parâmetros. Do + ao editor: ~180–300 ms (n=1).

### E3 — Pilha de efeitos
- **AM:** lista recolhida com nome, olho (32×37 dp) e alça ≡. Expandir mostra só aquele efeito. Reordena **arrastando pela ≡ sem segurar**. O menu tem Detalhes, Restaurar padrão, Duplicar e Copiar efeito, e a lixeira fica no cabeçalho.
- **v1:** linha com nome, olho de 44 dp e alça ≡ de 32×44 dp. Expandir mostra só aquele efeito, com ⌄, ⋮ e lixeira no cabeçalho. **O reordenar não foi testado.**

### E4 — Controles dos parâmetros
- **AM:** régua de traços relativa e invertida, igual para todos os efeitos vistos.
- **v1:** régua por parâmetro com valor e unidade ("8px", "0°") e interruptores. O mesmo kit da régua do AM em comportamento, mas com o desenho próprio do AUREA.

### E5 — Arrastar um parâmetro pesado
- **AM:** **inconclusivo.** O Gaussian Blur não aparece no preview do emulador. Registrado no REA.
- **v1:** com o Box Blur, raio 8→64, o preview fica em **resolução reduzida durante o arrasto** e chega à qualidade total **252 ms** depois de soltar (p90 935; n=5). A primeira corrida levou 1389 ms.

### E6 — Comparar o visual dos efeitos
**Não feito:** exige um aparelho real (os efeitos do AM não desenham no emulador). Registrado no REA.

## Geral

### G1 — Hápticos
- **AM:** HEAVY_CLICK no toque longo do playhead; tick leve (5 ms, amplitude 0,2) ao segurar o trackpad. **Nenhum** em encaixe, keyframe, mover clipe, reordenar, régua ou desfazer.
- **v1:**
  - HEAVY_CLICK ao pegar clipe ou camada, no toque longo do cabeçalho e no toque longo do play.
  - TICK no encaixe do clipe, em cada linha cruzada ao reordenar e no toque na régua.
  - CLICK ao soltar a camada.
  - **Nenhum** no encaixe ao centro do preview, na régua do efeito, no desfazer e no ◆.

### G2 — Transições de painel
- **AM:** a troca de painel anima em 75–100 ms, e do toque ao painel assentado são **259–275 ms** (n=2).
- **v1:** a abertura anima em **158 ms** (p90 166; n=4), e do toque ao painel assentado são **317 ms** (p90 352; n=4).

### G3 — Onde ficam as ações
- **AM:** velocidade, aparar à esquerda, dividir, aparar à direita e áudio no topo do painel da camada; copiar/colar na barra de play; excluir no topo.
- **v1:** Split, Trim start/end, Speed e Audio no painel da camada; Delete, 3D, Motion blur, Parent e More na barra do topo; Copiar/colar e Marcar na barra de play.

### G4 — Tamanhos (v1, uiautomator)

| Elemento | Tamanho |
|---|---|
| Passo das linhas | 32 dp |
| Losango | 9,1×14,5 dp |
| Botão do trilho | 46×72 dp |
| Olho do efeito | 44 dp |
| Alça ≡ do efeito | 32×44 dp |
| Desfazer | 40×45 dp |
| Barra de play | 40–48 dp |
| Olho do cabeçalho da camada | **24,8×21,3 dp** (abaixo de 44 dp) |
| Cor da paleta | 30 dp |

No AM, a alça de aparar tem 30×23 dp e o ◆ tem 59,8×50,3 dp.

### G5 — Primeira abertura
- **AM:** avaliação de codec, anúncio em tela cheia (online) e paywall com X. O paywall volta ao criar projeto e ao reabrir o app.
- **v1:** folha "Aurea updates" e depois a tela inicial vazia com "Tap New project…".
