# AUREA v1 × Alight Motion — gaps priorizados (Fase 2)

Fontes: `AM_behavior_spec.md`, `measurements.json` e `AUREA_architecture.md`. Tudo foi medido no emulador Pixel 6 / API 35, sem rede; a v1 foi medida no modo **Composição**.

**Prioridade = impacto ÷ custo**, com custo P = 1, M = 2 e G = 3. Nos empates, vem antes o maior impacto.

> **Status: CHECKPOINT.** Nada foi implementado. A Fase 3 só começa depois do OK do dono.

---

## Os 10 maiores gaps

| # | Gap | AM | AUREA v1 | Impacto | Custo | Prior. |
|---|---|---|---|---|---|---|
| 1 | **Aparar arrastando a borda não funciona** (T7) | Alça de 30×23 dp, sem segurar, balão com Início/Fim/Duração | Nenhum arrasto entre −15 e +11 dp apara: tudo rola. Sem alça desenhada; só os botões "Trim at the playhead" funcionam. O código tem `TRIM_START/END`. | 5 | P | **5,0** |
| 2 | **Timeline sem inércia** (T1) | Fling de 1775 px / 934 ms, τ = 156 ms | Para ao soltar (~431 px num fling de 500 px) | 4 | P | **4,0** |
| 3 | **Pinça sem âncora** (T3) | O ponto sob os dedos fica sob os dedos (1,00 → 0,96 s) | O tempo sob o dedo foge (2,94 → 2,34 s numa pinça de 3×) | 4 | P | **4,0** |
| 4 | **Segurar demais para pegar um clipe** (T6) | 200–225 ms | 350–400 ms (n=6) | 3 | P | **3,0** |
| 5 | **Efeito adicionado não abre os parâmetros** (E1/E2) | Volta com os parâmetros abertos | Volta com o efeito recolhido (+1 toque). Na segunda visita as categorias mudaram de lugar. | 3 | P | **3,0** |
| 6 | **Sem encaixe no playhead ao mover clipe** (T6) | Também não tem | Encaixa só em keyframes de outras camadas (n=7 sem encaixe a ≤ 2,5 dp). O prompt pede playhead, bordas, keyframes e marcadores. | 3 | P | **3,0** |
| 7 | **Painel grande e preview que encolhe** (P1, hipótese 1) | Painel de 21,9%; preview fixo; a timeline recolhe para a linha da camada | Transformar ocupa **40%**, o preview encolhe (238–1030 px) e da timeline sobram a régua e 1 linha | 5 | M | **2,5** |
| 8 | **Preview demora a ficar nítido depois do scrub** (T4) | Assenta 304 ms depois da última mudança | Quadro nítido **723 ms** depois de soltar (p90 761) | 4 | M | **2,0** |
| 9 | **Hápticos incompletos** (G1, prompt 7.6) | Quase nenhum | Bons no clipe e na camada. Faltam no encaixe ao centro do preview, no ◆, no valor no limite e no reset. | 2 | P | **2,0** |
| 10 | **Área de toque pequena** (G4) | — | O olho do cabeçalho da camada tem **24,8×21,3 dp** (o prompt pede ≥ 44 dp) | 2 | P | **2,0** |

## Tabela completa

| Cen. | AM | AUREA v1 | Gap | Imp. | Custo | Prior. |
|---|---|---|---|---|---|---|
| T1 | Fling com inércia | Sem inércia | Sim (#2) | 4 | P | 4,0 |
| T2 | Trava em ~45° | Trava em 45–55° | Não | — | — | — |
| T3 | Âncora no ponto focal | Sem âncora | Sim (#3) | 4 | P | 4,0 |
| T4 | Atraso de 57 ms; assenta em 304 ms | Atraso de 28 ms; nítido em 723 ms | Só o assentar (#8) | 4 | M | 2,0 |
| T5 | Painel em 68 ms | Painel em 153 ms | Sim | 3 | M | 1,5 |
| T6 | Segurar 200–225 ms; sem encaixe nem auto-rolagem | Segurar 350–400 ms; encaixe em keyframes com TICK; auto-rolagem que **salta o playhead** para o meio | Segurar (#4), playhead (#6), salto do playhead | 3 / 3 / 2 | P | 3,0 / 3,0 / 2,0 |
| T7 | Alça de 30×23 dp | Arrasto não apara | Sim (#1) | 5 | P | 5,0 |
| T8 | Toque longo no playhead → miniatura | Clipe: pegar; cabeçalho: multisseleção | Não (escolhas diferentes) | — | — | — |
| T9 | ≡ + segurar | ≡ + segurar 450 ms + hápticos | Não | — | — | — |
| T10 | Keyframes só no clipe selecionado; toque não move | Keyframes em todas as camadas; toque salta e seleciona | Sem filtro pela aba ativa (hipótese 3) | 3 | M | 1,5 |
| T11 | 69 ms; 0,891 s/s | 70 ms; 0,993 s/s | **v1 melhor** | — | — | — |
| T12 | Oculta esmaecida | Oculta não esmaece o clipe | Sim | 1 | P | 1,0 |
| P1 | 2 toques; painel de 21,9% | 2 toques; painel de 40%; preview encolhe | Sim (#7) | 5 | M | 2,5 |
| P2 | Ícones, 1 toque | Abas, 1 toque | Não | — | — | — |
| P3 | 0,9 un/px | 1,14 un/px depois de 19 px de folga; Fine 0,26 | Não (o modo fino por distância vertical do prompt não existe) | 2 | P | 2,0 |
| P4 | Teclado próprio | Arrastar o número funciona; o toque abre **diálogo** | Diálogo modal (o prompt pede nenhum) | 2 | M | 1,0 |
| P5 | ◆ fixo | ◆ fixo com estado + Auto-Key | Faltam ‹ › nos efeitos (mapa §4.1) | 2 | P | 2,0 |
| P6 | Play normal | Play normal (0/144); mais curvas | **v1 melhor**; a hipótese 6 não se reproduziu | — | — | — |
| P7 | 79 ms | 0 ms | **v1 melhor** | — | — | — |
| P8 | Sem encaixe | Encaixa no centro + HUD | **v1 melhor** (falta só o háptico, #9) | — | — | — |
| P9 | ← e preview vazio | ← e preview vazio; **deslizar não fecha** | Deslizar para fechar | 2 | P | 2,0 |
| P10 | 1 gesto = 1 desfazer | Igual | Não | — | — | — |
| E1 | 6 toques | 6 toques; categorias mudam de lugar | Ordem instável (#5) | 3 | P | 3,0 |
| E2 | Abre os parâmetros | Não abre | Sim (#5) | 3 | P | 3,0 |
| E3 | Reordenar sem segurar | Reordenar **não testado** | A medir | — | — | — |
| E4 | Régua igual para todos | Régua + unidade; sem duplo toque para resetar | Duplo toque para resetar | 2 | P | 2,0 |
| E5 | Inconclusivo (emulador) | Rascunho no arrasto; nítido em 252 ms (p90 935) | A comparar no aparelho | — | — | — |
| E6 | Não feito | Não feito | Neutralidade dos efeitos sem teste genérico (mapa §5) | 3 | M | 1,5 |
| G1 | Quase sem háptico | Hápticos em clipe e camada | #9 | 2 | P | 2,0 |
| G2 | Assenta em 259–275 ms | Assenta em 317 ms; anima em 158 ms | Abertura mais lenta | 3 | M | 1,5 |
| G4 | — | Olho do cabeçalho de 24,8 dp | #10 | 2 | P | 2,0 |

**Onde a v1 já é melhor (manter na v2):**
- ritmo da reprodução (0,993 s/s);
- primeira reação do scrub (28 ms);
- cor instantânea (0 ms);
- encaixe ao centro com HUD no preview;
- encaixe de clipe com háptico e auto-rolagem;
- toque no losango que leva ao keyframe;
- mais curvas no editor;
- arrastar o número para mudar o valor;
- adicionar efeito rápido (~0,2–0,3 s contra 4,7 s).

---

## Benchmark de tarefas (5.4) — AM × v1

> **Ainda sem cronômetro.** Os toques abaixo foram contados pelo caminho observado nas medições, não por execução cronometrada. As 3 execuções por tarefa (mediana de toques e segundos) ficam para logo depois do OK, junto da v2, para os três lados saírem do mesmo roteiro. As tarefas de dois dedos ficam com o dono.

| # | Tarefa | AM (toques) | v1 (toques) | Observação |
|---|---|---|---|---|
| 1 | Escala 0 → 100% em 0,5 s com easing suave | ~15 | ~15 | Mesmo caminho: 3 até a escala, ◆, teclado ×2, régua, curva e pronta |
| 2 | Posição com 3 keyframes + curva do meio | ~11 | ~11 | Na v1, o toque no losango leva ao keyframe; no AM é preciso arrastar a régua com precisão |
| 3 | Blur num vídeo, animado de 0 a 30 | ~15 | ~15 | Na v1 o efeito não abre sozinho; no AM o passo extra é "Standard Settings" |
| 4 | Trocar a ordem de 2 efeitos e desligar um | 4 | 4 (não testado) | Falta medir o reordenar da pilha na v1 |
| 5 | Cortar no marcador da batida | n/d | ~6 | AM: marcador não observado. v1: o botão "Marcar" existe; marcar tocando durante o play não foi testado |
| 6 | Aparar o fim de 3 clipes para terminarem juntos | 7 (playhead + aparar ×3) | 7 | Na v1 só vai pelos botões, porque o arrasto não apara (#1) |
| 7 | Cor do texto por hex | ~5 | ~5 | Estimado; o caminho da cor do texto não foi cronometrado |
| 8 | Mover um objeto e alinhá-lo ao centro | 2 + ajuste manual | **2** | A v1 encaixa no centro; o AM não |
| 9 | Desfazer o último ajuste de slider | 1 | 1 | 1 toque = 1 gesto nos dois |
| 10 | Achar e editar um keyframe de rotação (6 parâmetros animados) | ~5 | ~5 | Nenhum dos dois filtra os losangos pelo parâmetro (hipótese 3). **Correção (Fase 3):** a v1 filtra, sim, com o painel do parâmetro aberto (`timelineFocus`, `TimelineEmphasisTest`). A medição não viu o filtro, e o motivo não foi apurado. |

---

## Plano de implementação (Fase 3, na ordem, só depois do OK)

Tudo fica atrás de `ui_v2`, em Android e iOS no mesmo trabalho, num commit por item, na branch `feat/ui-v2-rea`.

**0. Base**
- Flavor `beta` (`.beta`, "AUREA Beta").
- Flag `ui_v2` gravada **no aparelho**, não no projeto.
- Opção "Interface nova (teste)" nos Ajustes.
- Volta à v1 depois de 2 crashes.
- Risco: o primeiro flavor renomeia as tasks (`assembleRelease` → `assembleProdRelease`). Vou usar um flavor `prod` padrão e conferir os scripts de release antes de qualquer outra coisa.

**1. Gestos da timeline** (gaps #1, #2, #3, #4, #6)
- Aparar pela borda com área ≥ 44 dp e balão de tempo/duração.
- Fling com τ ≈ 150 ms.
- Pinça ancorada no ponto focal.
- Segurar ~200–250 ms para pegar um clipe.
- Encaixe no playhead, nas bordas, nos keyframes e nos marcadores, com distância em dp.
- A auto-rolagem deixa de mover o playhead.
- Teste: playhead monotônico.

**2. Inspetor que não cobre a timeline** (gap #7 e hipóteses 1, 3 e 5)
- Painel de altura fixa (~22–25%) e preview que não muda de tamanho.
- Fileira de abas.
- A timeline mostra só os keyframes do parâmetro ativo (os outros apagados).
- Teclado numérico sem diálogo: ele empurra o painel, nunca a timeline.

**3. Fluxo de efeitos** (gap #5)
- O painel abre nos parâmetros depois de adicionar.
- A ordem das categorias não muda.
- Duplo toque reseta, com háptico e undo.
- ‹ › entre keyframes também nos efeitos.

**4. Preview depois do gesto** (gap #8, no motor C++ compartilhado)
- Qualidade total em ≤ 150 ms depois de soltar o scrub ou o slider.
- O último pedido vence.

**5. Sensação** (gaps #9 e #10)
- Hápticos consistentes.
- Áreas de toque ≥ 44 dp.
- Deslizar o painel para baixo fecha.
- Abertura do painel em ≤ 200 ms.

**6. Neutralidade dos efeitos** (E6)
- Um teste no motor que percorre o registro inteiro.
- O total é de **cerca de 350 efeitos, não 38**: conflito com o prompt, registrado no mapa da v1.

**Fase 4 — verificação:** testes unitários, capturas de tela, os mesmos cenários T, P e E na v2 (`aurea_v2` em `measurements.json`), regressão de projetos (pixels idênticos) e revisão por um subagente independente.

---

## Desconhecidos registrados no REA

| ID | Pergunta | Severidade |
|---|---|---|
| `unk_3c9c5fbac2ca…` | Por que a alça de aparar da Composição não recebe o gesto? | Alta |
| `unk_8be2403aae01…` | Frame time real (p90 e jank) do AM e da v1: exige aparelho físico | Alta |
| `unk_b6f0a727965…` | O encaixe no playhead existe só no modo Edição ou está quebrado na Composição? | Média |
| `unk_067cba96c506…` | E5 e E6 do AM: exigem aparelho com GPU | Média |
| `unk_295c5d13730b…` | Curva real da auto-rolagem da v1 (hoje estimada em ~900 px/s) | Baixa |

## Conflitos entre o prompt e o que foi encontrado

1. **"38 efeitos":** o registro tem cerca de 350. A migração para o descritor e o teste de neutralidade valem para todos.
2. **Hipótese 6 (o playhead vai e volta com a curva aberta):** não se reproduziu no emulador (0 retrocessos em 144 amostras). Os três candidatos do mapa da v1 precisam do aparelho do dono.
3. **Metas de frame time:** não dá para medir no emulador. Ficam para o aparelho de entrada.
4. **"A auto-rolagem deixa de mover o playhead" (Fase 3, item 1):** na timeline da Composição o playhead fica fixo no meio e a vista é o próprio playhead. Rolar a vista sem mover o tempo pede separar as duas coisas na timeline inteira, nas duas plataformas. Isso não entrou no item 1: lá a auto-rolagem segue como na v1. Fica registrado para decidir com o dono. Pelo mesmo motivo, a pinça ancorada da v2 muda o tempo sob o playhead (o instante sob os dedos fica parado, como no AM).
