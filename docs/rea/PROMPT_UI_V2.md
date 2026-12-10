# PROMPT — AUREA UI v2 (VERSÃO DE TESTE) · Estudo do Alight Motion com REA

> Prompt original do dono, colado na sessão de 10/12/2026. Decisões tomadas na mesma data (substituem o texto onde divergem):
> - **Fonte do Alight Motion:** só o app **oficial** da Play Store, num emulador com Play Store (`Aurea_Play_API35`). O APK de site de mod (`latestmodapks.com`, assinado por um certificado genérico `C=IN`, SHA-256 `3b61c2a8…628a`) **não** é instalado nem usado.
> - **Plataformas:** a UI v2 entra no **Android e no iOS** (regra de paridade do `AGENTS.md`), atrás da mesma flag `ui_v2`, com as regras de edição no motor C++.
> - **Build de teste:** flavor novo `beta` (`applicationIdSuffix ".beta"`, nome "AUREA Beta"), separado do buildType `alpha`.
> - **Desempenho:** o emulador serve para fluxo, UI e contagem de toques. Frame time e jank só valem em aparelho físico.

---

## 0. QUEM VOCÊ É E QUAL É A MISSÃO

Você é engenheiro sênior de Android, especialista em editores de vídeo e motion para celular (timeline, gestos, renderização em GPU, UI de parâmetros). Vai trabalhar no repositório do **AUREA**, um editor de motion graphics mobile.

**O problema, nas palavras dos usuários:**
- A timeline **não é responsiva**: trava, atrasa, o dedo não "cola" nela.
- A **UI dos parâmetros dos efeitos** é complicada.
- A **edição** como um todo é difícil: muitos cliques, coisas escondidas, fluxos longos.

**A missão:** usar o **REA** (ferramentas de engenharia reversa via ADB) para **estudar, medir e documentar como o Alight Motion se comporta**: como a timeline responde, como os parâmetros são editados, quantos toques cada tarefa leva, quais gestos existem, como fica a sensação ao toque. Com essa especificação, você vai **reimplementar no AUREA, com código próprio**, uma **versão de TESTE (UI v2)** que o dono do produto vai instalar, testar e **aprovar ou rejeitar**.

**O resultado precisa ser:**
1. Uma especificação comportamental medida do Alight Motion (números, não opiniões).
2. Um relatório de gaps, AM × AUREA, priorizado.
3. A UI v2 do AUREA implementada atrás de feature flag, instalável **lado a lado** com a versão atual.
4. Provas: métricas antes/depois, testes e um roteiro de aprovação para o dono testar.

---

## 1. REGRAS INVIOLÁVEIS

### 1.1 Sala limpa (clean-room): copiar o COMPORTAMENTO, nunca o código

O objetivo é que o AUREA **se comporte tão bem quanto** o Alight Motion, e não que contenha pedaços dele. Isso protege o AUREA de remoção da loja, de processo e de herdar bugs alheios.

| PODE | NÃO PODE |
|---|---|
| Observar o app rodando: telas, hierarquia de views, tempos, gestos, animações | Copiar, colar ou "traduzir linha a linha" código decompilado |
| Medir: tamanhos em dp, durações em ms, limiares de gesto, frame time | Extrair ou reutilizar ícones, imagens, fontes, sons, layouts XML, strings ou shaders |
| Ler a estrutura estática **só para entender a arquitetura** (ex.: "a timeline é uma View única desenhada em Canvas") e registrar como **conclusão em texto** | Usar Frida, hooks ou instrumentação **no Alight Motion** |
| Renderizar padrões de teste no AM e comparar visualmente o resultado dos efeitos (caixa-preta) | Capturar ou chamar APIs/servidores do Alight Motion, burlar licença, premium ou marca d'água |
| Usar Frida, profiling e instrumentação **à vontade no AUREA** (o app é nosso) | Reproduzir a identidade visual do AM. O AUREA mantém a dele: azul-preto, timeline roxa, playhead vermelho, ícones brancos, detalhes azul-claro |

**Processo obrigatório de duas fases:**
- **Fase de estudo** (seções 4 e 5): o produto é **só** documentação: `docs/rea/AM_behavior_spec.md` + `docs/rea/measurements.json`.
- **Fase de implementação** (seção 7): você implementa **a partir da especificação**, nunca com o código decompilado aberto. Se precisar de um detalhe que falta, volte ao app rodando e **meça**; não vá ao bytecode.

### 1.2 Segurança do usuário: a versão de teste não pode prejudicar ninguém

- **Feature flag `ui_v2`**, desligada por padrão no build de produção.
- **Build de teste separado** (flavor `beta` com `applicationIdSuffix ".beta"` e nome "AUREA Beta"), instalável **lado a lado** com o app atual. O usuário de produção **nunca** recebe a v2 sem querer.
- **Formato de projeto intocado.** A UI v2 lê e grava exatamente o mesmo formato. Se for **indispensável** mudar o schema: migração versionada, backup automático do projeto antes, e a v1 continua abrindo o projeto. Se não der para garantir isso, **não mude**.
- **Paridade de funções:** toda ação que existe na v1 tem de ser alcançável na v2. Gere a tabela `docs/rea/v1_to_v2_action_map.md` (ação → onde estava → onde está agora → número de toques antes/depois). Nenhuma linha pode ficar com "removido" sem aprovação explícita.
- **Botão de volta:** em Configurações, "Interface nova (teste)" liga/desliga a v2 na hora, sem perder o projeto aberto.
- **Fallback automático:** se a v2 der crash 2 vezes seguidas na inicialização ou ao abrir um projeto, o app volta sozinho para a v1 e mostra um aviso discreto.
- **Nunca** apagar dados, projetos, presets ou configurações do usuário. Nenhum comando destrutivo no dispositivo sem perguntar.
- **Commits pequenos e reversíveis**, um por módulo, em branch própria `feat/ui-v2-rea`. Nada de push, merge ou release sem pedido explícito.

### 1.3 Honestidade nas medições
- Todo número na especificação tem **método**, **dispositivo** e **nº de amostras** (mínimo 5 repetições por medição de tempo; reportar mediana e p90).
- O que não for possível medir entra como **desconhecido** (use `record_unknown` do REA), nunca como chute apresentado como fato.
- Hipóteses de conversas anteriores (seção 6) são **hipóteses**: confirme ou derrube com medição.

---

## 2. FERRAMENTAS

Antes de tudo, carregue a skill **`reverse-engineer-anything`** (se estiver disponível na sessão) e siga o fluxo dela para alvos Android.

### 2.1 REA — o que usar e para quê

| Objetivo | Ferramentas REA |
|---|---|
| Achar dispositivo/emulador e os pacotes | `list_adb_devices`, `inspect_adb_device`, `inspect_adb_display`, `list_adb_packages`, `resolve_adb_packages`, `inspect_adb_package` |
| Abrir/fechar apps | `start_adb_app`, `stop_adb_app` |
| Print e hierarquia de UI | `capture_adb_screen`, `inspect_adb_window`, `observe_native_ui` |
| Cenários de interação gravados (antes/depois de uma ação) | `capture_native_ui_scenario`, `trace_native_ui_action`, `capture_process_scenario`, `compare_process_captures` |
| Logs e estado | `read_adb_logcat`, `list_adb_processes`, `read_adb_setting`, `collect_adb_bugreport` (só se necessário) |
| Arquitetura do AM (**só leitura, só conclusões**) | `pull_adb_package`, `decode_android_resources`, `project_android_application_graph`, `search_android_classes`, `inspect_android_class` |
| Instrumentar e perfilar **o AUREA** | `start_frida_session`, `instrument_with_frida`, `observe_native_calls`, `trace_native_values` |
| Antes × depois do AUREA | `compare_application_versions`, `find_changed_behavior`, `compare_process_captures` |
| Rastreabilidade | `record_unknown`, `update_unknown`, `list_unknowns`, `export_evidence_bundle` |

### 2.2 ADB complementar (medições que o REA não faz sozinho)

```bash
# Ver toques na tela durante a gravação (para medir latência e gestos)
adb shell settings put system show_touches 1
adb shell settings put system pointer_location 1   # desligar depois: 0

# Gravar a tela (contar quadros entre o toque e a reação)
adb shell screenrecord --bit-rate 20000000 /sdcard/cena.mp4

# Frame time / jank do app em foco
adb shell dumpsys gfxinfo <pacote> reset
#   ... executar a interação ...
adb shell dumpsys gfxinfo <pacote> framestats

# Gestos sintéticos reprodutíveis (1 dedo)
adb shell input swipe x1 y1 x2 y2 <duracao_ms>
adb shell input motionevent DOWN x y ; adb shell input motionevent MOVE x y ; adb shell input motionevent UP x y

# Trace detalhado (render thread, UI thread, GPU)
# Perfetto: adb shell perfetto -c - --txt -o /data/misc/perfetto-traces/t.pftrace  (config com gfx, view, sched)
```

**Gestos de 2 dedos** (pinça para zoom, rotação) não saem bem com `input`. Para eles, prepare o cenário, ligue `pointer_location` + `screenrecord` e **peça ao dono que execute o gesto** com instruções exatas ("pinça horizontal lenta na timeline, de 2 para 6 cm, em ~1 s"). Depois, analise o vídeo quadro a quadro.

**Restaure** `show_touches` e `pointer_location` para 0 no fim.

### 2.3 Dispositivos
- Use **o mesmo dispositivo e a mesma resolução** para AM e AUREA. Registre modelo, Android, densidade (dpi) e taxa de atualização.
- Se houver um aparelho físico de entrada (alvo histórico: GPU **Mali G52**), as medições de performance **valem nele**. O emulador serve para fluxo e UI; para frame time, não.
- Pacote do Alight Motion: confirme com `resolve_adb_packages` (normalmente `com.alightcreative.motion`). Pacote do AUREA: `<PACOTE_DO_AUREA>` (descubra com `list_adb_packages` se não estiver no `build.gradle`).

---

## 3. FASE 0 — CONHECER O AUREA ANTES DE TOCAR EM NADA

1. **Stack:** Views + Canvas? Jetpack Compose? Flutter? Engine nativa (C++/OpenGL ES/Vulkan)? Onde roda o render do preview e em qual thread?
2. **Mapa dos módulos** em `docs/rea/AUREA_architecture.md`:
   - Timeline: arquivo(s), como é desenhada, como recebe gestos, como rola e dá zoom, como desenha keyframes, waveform e miniaturas.
   - Inspetor/painel de parâmetros: como é montado, se é gerado a partir de um schema ou escrito à mão por efeito.
   - Sistema de efeitos: como cada um dos **38** declara parâmetros (tipo, faixa, padrão), onde ficam os shaders.
   - Preview: pipeline de render, cache, o que acontece durante scrub e drag.
   - Undo/redo: granularidade (um gesto de slider gera 1 passo ou 200?).
   - Modelo de projeto e serialização (para garantir a regra 1.2).
3. **Baseline de performance da v1** (guarde em `docs/rea/measurements.json` → `aurea_v1`), com um projeto padrão de teste que você vai criar e reutilizar sempre:
   - **Projeto de teste "P40":** 40 camadas (vídeo 1080p, imagens, 10 textos, 5 formas, 1 áudio de música de 60 s), 8 efeitos espalhados, ~150 keyframes.
   - Medir: frame time p50/p90/p99 e % de jank ao **rolar** a timeline, ao dar **zoom**, ao **arrastar clipe**, ao **arrastar playhead (scrub)**, ao **reproduzir**, ao **arrastar um slider** de efeito.
   - Latência toque → primeiro quadro de reação (screenrecord a 60 fps, contar quadros).
4. **Benchmark de tarefas** (seção 5.4) executado na v1: toques e tempo por tarefa.

---

## 4. FASE 1 — ESTUDO DO ALIGHT MOTION COM REA (CAIXA-PRETA EM TEMPO DE EXECUÇÃO)

Para **cada cenário** abaixo: `capture_native_ui_scenario` (antes/depois), `inspect_adb_window` (hierarquia, bounds, tamanhos), screenrecord com toques visíveis e `gfxinfo`. Registre tudo em `docs/rea/AM_behavior_spec.md`, uma seção por cenário, sempre com: **o que o usuário faz → o que o app faz → números medidos → por que isso funciona**.

Crie no AM um projeto equivalente ao P40 (mesma mídia, sem conta premium nem nada que exija login) para as medições serem comparáveis.

### 4.1 Timeline — responsividade e gestos

| # | Cenário | O que medir |
|---|---|---|
| T1 | Rolar a timeline na horizontal, devagar e com fling | Inércia: duração e curva de desaceleração; frame time; se a régua e as trilhas rolam juntas |
| T2 | Rolar na vertical entre camadas | É a mesma superfície ou listas aninhadas? Conflito entre eixos (como decide horizontal × vertical, ângulo/limiar) |
| T3 | Zoom com pinça | Faixa mínima/máxima (px por segundo, quadros visíveis); **âncora no ponto focal dos dedos?**; suavidade; se há níveis discretos ou contínuos |
| T4 | Arrastar o playhead / scrub na régua | Atraso dedo → playhead (em quadros); se o preview atualiza durante o arraste e em qual resolução; snap a quadros inteiros |
| T5 | Tocar em uma camada para selecionar | Área tocável real (dp); feedback visual; tempo até o painel abrir |
| T6 | Arrastar um clipe no tempo | Limiar para começar o arraste (touch slop); auto-rolagem na borda (velocidade, zona em dp); **snap**: alvos (playhead, bordas, keyframes, marcadores), distância de captura em dp, **háptico ao encaixar** |
| T7 | Aparar (trim) início/fim | Tamanho da alça tocável vs. desenhada; lupa/zoom automático; indicador de tempo durante o trim |
| T8 | Toque longo em camada | Duração até disparar (ms); o que abre; háptico |
| T9 | Mover camada para outra trilha / reordenar | Como indica destino; animação de reorganização (duração/easing) |
| T10 | Keyframes na timeline | Quais keyframes aparecem (da camada inteira ou do parâmetro ativo?); tamanho do diamante e da área tocável; arrastar keyframe; seleção múltipla; tocar no diamante → o que acontece |
| T11 | Reprodução | Playhead suave? A timeline acompanha (página ou rolagem contínua)? Frame time durante o play |
| T12 | Densidade visual | Waveform no áudio/vídeo, miniaturas, cor e ícone por tipo, rótulos: o que existe e em qual zoom aparece ou some |

### 4.2 Painel de parâmetros / inspetor

| # | Cenário | O que medir |
|---|---|---|
| P1 | Da seleção da camada até o primeiro parâmetro editável | **Nº de toques**; altura do painel (% da tela); **o painel cobre a timeline?**; o preview redimensiona? |
| P2 | Trocar entre parâmetros (posição → escala → rotação...) | Abas? Lista? Nº de toques; rolagem horizontal; indicador de "há mais" |
| P3 | Slider | O toque **pula** o valor para onde o dedo está ou o arraste é **relativo**? Sensibilidade (unidades por dp); **modo fino** (afastar o dedo, segundo dedo, toque longo?); valor ao vivo no preview durante o arraste; passo |
| P4 | Campo numérico | Tocar abre teclado? Arrastar sobre o número altera o valor? Duplo toque reseta? Unidades exibidas |
| P5 | Botão de keyframe | Posição fixa? O que muda de estado (vazio/cheio/entre keyframes); ir para anterior/próximo; tamanho tocável |
| P6 | Editor de curva/easing | Como abre; presets; arrastar alças; **o que acontece com o playhead e a reprodução com ele aberto** |
| P7 | Cor | Seletor: roda/quadrado, hex, conta-gotas, recentes |
| P8 | Ponto/posição | Editado no preview (alça na tela) ou só em números? Arrastar no preview move o objeto? Guias de alinhamento e snap no canvas |
| P9 | Fechar/voltar | Gesto (deslizar para baixo, tocar no preview, botão); há diálogo modal em algum ponto? |
| P10 | Undo depois de arrastar um slider | Desfaz o gesto inteiro (1 passo) ou um pedacinho? |

### 4.3 Efeitos

| # | Cenário | O que medir |
|---|---|---|
| E1 | Abrir a lista para adicionar efeito | Nº de toques; organização (categorias, busca, recentes, favoritos); miniaturas de prévia? |
| E2 | Adicionar o efeito | O que fica aberto depois (já nos parâmetros dele?); tempo até aparecer no preview |
| E3 | Pilha de efeitos | Reordenar (arrastar? alça?); ligar/desligar; recolher/expandir; vários abertos ou só um |
| E4 | Parâmetros do efeito | Mesmos controles e regras da seção 4.2? Consistência entre efeitos diferentes |
| E5 | Arrastar parâmetro pesado (ex.: blur forte) | O preview cai de resolução durante a interação? Quanto tempo leva para voltar à qualidade total ao soltar |
| E6 | Comparação visual (caixa-preta) | Para os efeitos em comum com o AUREA: renderize **padrões de teste próprios** (grade, degradê, barras de cor, texto) com os mesmos valores nos dois apps, exporte o quadro e compare. Registre a diferença de comportamento ("o glow do AM soma em espaço linear e preserva cor saturada"), **nunca** o shader |

### 4.4 Edição geral e sensação

| # | Cenário | O que medir |
|---|---|---|
| G1 | Feedback háptico | Em quais ações há vibração (snap, toque longo, keyframe criado, limite de valor) |
| G2 | Animações de UI | Abrir/fechar painel, trocar aba, seleção: duração (ms) e tipo de easing (estime pelos quadros) |
| G3 | Barra de ações | Onde ficam dividir/duplicar/excluir/agrupar; ficam no painel ou fora dele? |
| G4 | Tamanhos | Altura de trilha, alça de trim, diamante, botões: desenhado × área tocável (dp) |
| G5 | Estados vazios e primeira vez | O que o app mostra para quem nunca usou |

### 4.5 Arquitetura (estática, limitada, só conclusões)
Use `decode_android_resources` / `project_android_application_graph` / `search_android_classes` **apenas** para responder perguntas de arquitetura, como:
- A timeline é uma View customizada única (Canvas) ou listas (RecyclerView) aninhadas?
- O preview roda em SurfaceView/TextureView com thread de render própria?
- Os parâmetros são gerados por um descritor comum ou escritos à mão?

Escreva a **resposta em uma frase** na spec. Não copie classes, métodos, nomes internos, constantes de código nem XML.

---

## 5. FASE 2 — SPEC, GAPS E BENCHMARK

### 5.1 `docs/rea/AM_behavior_spec.md`
Uma seção por cenário (T1–T12, P1–P10, E1–E6, G1–G5) com: comportamento, números (mediana/p90, n), print de referência **só para documentação interna** (pasta `docs/rea/captures/`, que **não** vai para o app nem para o repositório público; adicione ao `.gitignore`).

### 5.2 `docs/rea/measurements.json`
```json
{
  "device": {"model": "", "android": "", "dpi": 0, "refresh_hz": 0},
  "am":       {"T1": {"metric": "fling_decel_ms", "median": 0, "p90": 0, "n": 5, "method": "screenrecord 60fps"}},
  "aurea_v1": {},
  "aurea_v2": {}
}
```

### 5.3 `docs/rea/AUREA_gap_report.md`
Tabela por cenário: **AM | AUREA v1 | gap | impacto no usuário (1–5) | custo (P/M/G) | prioridade**. Ordene por impacto ÷ custo. Destaque os **10 maiores gaps** no topo.

### 5.4 Benchmark de tarefas (rodar no AM, na v1 e depois na v2)
Contar **toques** e **tempo** (mediana de 3 execuções feitas por você via ADB quando possível; as de 2 dedos, pelo dono):

1. Selecionar um texto e animar a escala de 0% → 100% em 0,5 s com easing suave.
2. Animar posição de um objeto com 3 keyframes e ajustar a curva do do meio.
3. Adicionar Blur Gaussiano a um vídeo e animar a intensidade de 0 → 30.
4. Trocar a ordem de 2 efeitos na pilha e desligar um deles.
5. Cortar um clipe exatamente na batida da música (com marcador).
6. Aparar o fim de 3 clipes para terminarem juntos (snap).
7. Mudar a cor de um texto usando um hex.
8. Mover um objeto no preview e alinhá-lo ao centro.
9. Desfazer o último ajuste de slider (tem de ser 1 toque = 1 gesto).
10. Encontrar e editar um keyframe de rotação numa camada com 6 parâmetros animados.

### ✋ CHECKPOINT
Ao terminar a Fase 2, **pare** e apresente ao dono: os 10 maiores gaps, o plano de implementação na ordem e o benchmark AM × v1. **Só comece a implementar depois do OK.** (Se o dono tiver dito que quer modo autônomo, siga direto e registre o plano no topo do relatório.)

---

## 6. HIPÓTESES JÁ LEVANTADAS (CONFIRMAR OU DERRUBAR COM MEDIÇÃO)

Vieram de análises anteriores do AUREA. Trate como hipóteses:

1. **Princípio central da UI do AM:** preview, controles do parâmetro e a linha de keyframes **daquele** parâmetro ficam visíveis ao mesmo tempo. Se o painel do AUREA cobre a timeline, o ciclo "rolar → olhar → ajustar → cravar keyframe" quebra.
2. **No máximo 2 toques** da camada até o parâmetro; parâmetros como **fileira de abas** rolável.
3. **A aba ativa define quais keyframes aparecem** na timeline. Keyframes de outros parâmetros aparecem apagados.
4. **Botões ‹◆› ◆ ∿ ↺** (anterior/próximo, criar, curva, resetar) em **posição fixa**: memória muscular.
5. **Altura do painel constante**: o preview não muda de tamanho ao trocar de seção.
6. **Bug conhecido:** com o editor de curva aberto, o play faz o playhead ir e voltar. Causa provável: código que força o playhead de volta para dentro do segmento entre keyframes. **O playhead pertence ao usuário e ao relógio; nada mais pode movê-lo.**
7. **Lentidão da timeline:** provável redesenho completo a cada quadro, alocação dentro do `onDraw`/draw loop, rolagem aninhada, waveform/miniatura recalculadas no zoom, texto medido a cada quadro.
8. **Efeitos:** parte do "bugado" é falha do teste de neutralidade (valores de desligado não produzem saída idêntica à entrada).

---

## 7. FASE 3 — IMPLEMENTAÇÃO DA UI v2 (A PARTIR DA SPEC)

Implemente por módulo, nesta ordem, **um commit por item**, tudo atrás de `ui_v2`. Os números abaixo são **metas iniciais**: substitua pelos valores medidos no AM quando a spec tiver um número melhor.

### 7.1 Timeline: arquitetura de responsividade (primeiro, porque é a reclamação nº 1)

**Render**
- **Uma única superfície rolável** (sem rolagem aninhada). Régua, trilhas e keyframes desenhados por um único componente com viewport (offset de tempo, px/s, offset vertical).
- **Camadas de desenho com cache:** fundo das trilhas, clipes, waveform/miniaturas e keyframes em camadas cacheadas; **durante o play, só o playhead é redesenhado por cima**.
- **Zero alocação no loop de desenho:** Paint, Path, RectF, listas e layouts de texto pré-alocados e reutilizados. Rótulos de camada com layout de texto em cache.
- **Culling:** desenhar só o que está visível no viewport (+ margem).
- **Waveform:** pirâmide de picos (mip levels) calculada uma vez, em background. **Zoom troca de nível, nunca recalcula.**
- **Miniaturas:** ladrilhos em cache por nível de zoom, decodificação assíncrona com prioridade para o que está na tela; placeholder enquanto carrega, **sem bloquear a UI**.
- **Densidade de keyframes:** quando ficam a menos de ~6 dp um do outro, desenhar como barra/agrupamento, não como diamantes sobrepostos.

**Gestos**
- Um único detector de gestos coordenado, com bloqueio de eixo (decidir horizontal × vertical nos primeiros dp de movimento, como medido em T2).
- **Fling com inércia** (curva medida em T1).
- **Pinça com âncora no ponto focal**: o instante sob os dedos fica sob os dedos durante todo o zoom. Zoom contínuo, limitado entre "projeto inteiro na tela" e "1 quadro ≈ 40 dp" (ajustar com T3).
- **Scrub:** o playhead segue o dedo **no mesmo quadro de exibição**. O preview atualiza com a estratégia da seção 7.4.
- **Arrastar clipe/keyframe/borda:** touch slop do sistema; **auto-rolagem** perto das bordas, com velocidade proporcional à proximidade; **snap** a playhead, bordas, keyframes e marcadores, com distância de captura em dp (não em tempo) e **háptico leve** ao encaixar.
- **Trim:** alça desenhada fina, **área tocável ≥ 44 dp**; balão com tempo/duração durante o arraste.
- **Toque longo:** duração do sistema (ou a medida em T8) + háptico.

**Conteúdo visual ("timeline com vida")**
- Waveform no áudio **e** no vídeo com som; tira de miniaturas no vídeo; cor + ícone por tipo de camada; rótulo por camada; marcadores e batidas na régua; marca na junção de corte; faixa de keyframes do **parâmetro ativo** (outros parâmetros apagados).

**Bugs a eliminar**
- Remover **qualquer** código que reposicione o playhead sem ação do usuário ou do relógio de reprodução (hipótese 6). Teste: abrir a curva e dar play faz o playhead avançar **monotonicamente** do início ao fim.

**Metas (aparelho de entrada, projeto P40):**
| Métrica | Meta |
|---|---|
| Frame time p90 ao rolar, dar zoom, arrastar e reproduzir | ≤ 16,6 ms (60 Hz) |
| Jank (frames lentos) | < 1% |
| Latência toque → reação | ≤ 2 quadros |
| Atraso playhead × dedo no scrub | 0 quadros de exibição |

### 7.2 Inspetor de parâmetros (reclamação nº 2)

**Layout**
```
┌────────────────────────────────────┐
│              PREVIEW               │  altura FIXA (não redimensiona)
├────────────────────────────────────┤
│ ⟨ Texto 3 · Mover e Transformar    │  trilha tocável (voltar)
├────────────────────────────────────┤
│ [Posição] Escala Rotação Opac. ›   │  fileira de abas rolável
├────────────────────────────────────┤
│  X ───────●──────  240 px          │  controles da aba ativa
│  Y ────●─────────  512 px          │
│        ‹◆›    ◆    ∿    ↺          │  POSIÇÃO FIXA, sempre
├────────────────────────────────────┤
│ régua · ═══◆═════◆══ (só desta aba)│  TIMELINE NUNCA COBERTA
└────────────────────────────────────┘
```
- **Nunca cobrir a timeline**: nem painel, nem teclado (o teclado numérico empurra/encolhe o painel, nunca a timeline).
- **≤ 2 toques** da camada até o parâmetro. Ao selecionar a camada, abrir direto na última seção/aba usada para aquele tipo de camada.
- **Nenhum diálogo modal** para editar valores.
- Fechar: deslizar o painel para baixo ou tocar no preview vazio.
- **Comandos** (dividir, duplicar, agrupar, vincular, excluir) ficam numa **barra de ações** acima da timeline, separados dos **editores**.

**Controles: um único kit, igual para TODOS os parâmetros e efeitos**
- **Slider relativo:** tocar não faz o valor pular; arrastar muda a partir do valor atual. Sensibilidade definida por parâmetro (faixa útil ÷ largura do slider).
- **Modo fino:** ao afastar o dedo verticalmente do slider (≥ 48 dp), a sensibilidade cai 10×, com indicador visual "fino".
- **Número arrastável:** arrastar sobre o valor muda o valor; tocar abre o teclado numérico com o valor selecionado; aceitar expressões simples (`+10`, `*2`).
- **Duplo toque** no controle → volta ao padrão (com háptico e com undo).
- **Unidade sempre visível** (px, %, °, s).
- **Faixa suave × faixa dura:** o slider cobre a faixa útil; o teclado aceita até o limite real.
- **Botão de keyframe** por parâmetro com 3 estados (sem animação / animado sem keyframe aqui / keyframe aqui).
- **Valor ao vivo:** o preview atualiza durante o arraste (seção 7.4).
- **Undo por gesto:** um arraste de slider = **1** passo de undo, consolidado ao soltar o dedo.
- **Edição direta no preview:** alças para posição, escala e rotação (pinça e rotação com dois dedos sobre o objeto), guias de alinhamento ao centro e às bordas com snap e háptico.

**Schema único de parâmetros (resolve a inconsistência entre efeitos)**
Cada efeito, e cada propriedade de camada, declara seus parâmetros num descritor; a UI é **gerada** a partir dele:
```kotlin
// Exemplo ilustrativo (adapte à stack real do AUREA)
ParamSpec(
  id = "radius", label = "Raio", type = FLOAT,
  default = 0f, hardMin = 0f, hardMax = 500f,
  softMin = 0f, softMax = 100f,   // faixa do slider
  step = 0.1f, unit = "px",
  scale = LINEAR,                 // ou LOG para parâmetros perceptuais (blur, glow)
  animatable = true, group = "Principal"
)
```
- Migre os **38 efeitos** para o descritor (sem mudar os IDs nem o formato salvo: regra 1.2).
- Parâmetros avançados de cada efeito ficam num grupo recolhido "Avançado".

### 7.3 Efeitos: lista, pilha e fluxo

- **Adicionar efeito:** busca no topo, **Recentes** e **Favoritos**, categorias, miniatura de prévia (renderizada uma vez, em cache). Depois de adicionar, o painel **já abre nos parâmetros do efeito**.
- **Pilha:** arrastar pela alça para reordenar (com animação de reorganização), olho para ligar/desligar, só um efeito expandido por vez, toque longo para duplicar/copiar/colar efeito.
- **Teste de neutralidade (bloqueante):** para cada um dos 38 efeitos, com os valores de "desligado" a saída tem de ser **idêntica pixel a pixel** à entrada. Teste automatizado; efeito que falhar entra no relatório como **bug**, não como "calibração".
- **Inventário:** `docs/rea/effects_inventory.md` com compila / renderiza / neutro / determinístico (quadro 200 direto == quadro 200 após reproduzir) / custo em ms a 720p / veredito.
- **Comparação visual com o AM** (de E6): ajuste o comportamento dos efeitos em comum **pelo resultado observado**, escrevendo shaders próprios.

### 7.4 Preview durante a interação (sensação de "instantâneo")
- O render **nunca** roda na thread de UI.
- **Qualidade adaptativa:** durante scrub, arraste de slider ou gesto no preview, renderizar em resolução reduzida (ex.: 50%) e/ou pular efeitos caros; **ao soltar**, renderizar em qualidade total em ≤ 150 ms.
- **Último pedido vence:** pedidos de quadro obsoletos são cancelados; nunca enfileirar 30 quadros atrasados.
- **Pré-decodificação** dos quadros vizinhos ao playhead.

### 7.5 Marcadores e batidas
- Criar marcador no playhead (botão fixo + duplo toque na régua) e **durante a reprodução**, tocando no ritmo.
- Mover, nomear, colorir, navegar entre marcadores.
- **Detectar batidas** na camada de áudio: sensibilidade, faixa (grave/médio/agudo/tudo), subdivisão, BPM editável. Batidas aparecem como traços finos, distintos dos marcadores.
- Marcadores e batidas são **alvos de snap** e permitem "cortar em todos os marcadores".

### 7.6 Sensação geral
- Háptico consistente: snap, toque longo, keyframe criado, valor no limite, reset.
- Animações de UI curtas (150–250 ms), com easing de saída suave; nada bloqueia o toque durante a animação.
- Áreas tocáveis ≥ 44–48 dp em tudo que é tocável, mesmo quando o desenho é menor.
- Primeira abertura da v2: 3 dicas curtas (onde ficam as abas, o botão fixo de keyframe e a barra de ações), dispensáveis e que não voltam.

---

## 8. FASE 4 — VERIFICAÇÃO (NADA É "PRONTO" SEM PROVA)

1. **Testes unitários:** matemática de zoom com âncora, snap (distância em dp → tempo), conversão de faixas linear/log, consolidação de undo por gesto, detector de eixo.
2. **Testes de UI/screenshot** do inspetor e da timeline nos estados principais (sem seleção, camada selecionada, efeito aberto, teclado aberto: a timeline continua visível).
3. **Macrobenchmark** de rolagem, zoom, scrub, play e arraste de slider no P40. Registrar em `measurements.json` → `aurea_v2` e comparar com `aurea_v1` e `am`.
4. **Regressão de projetos:** abrir N projetos antigos (inclua alguns reais, se o dono fornecer) com a v1 e a v2 e renderizar os quadros 0, meio e fim: **pixels idênticos**. Salvar na v2 e reabrir na v1: abre igual.
5. **Teste de neutralidade dos 38 efeitos** passando, ou falhas listadas como bugs com causa.
6. **Playhead monotônico** com o editor de curva aberto.
7. **Benchmark de tarefas** (5.4) na v2: toques e tempo, lado a lado com AM e v1.
8. **REA no AUREA:** `compare_application_versions` v1 × v2 e `capture_native_ui_scenario` dos cenários T/P/E na v2, para a mesma tabela da spec.
9. **Revisão independente:** peça a um subagente que **não** escreveu o código para revisar o diff contra as regras da seção 1 (sala limpa, flag, formato de projeto, paridade) e contra as metas. Corrija o que ele achar.
10. `export_evidence_bundle` com as capturas e medições da v2.

---

## 9. ENTREGÁVEIS

| Arquivo | Conteúdo |
|---|---|
| `docs/rea/AUREA_architecture.md` | Mapa da v1 (Fase 0) |
| `docs/rea/AM_behavior_spec.md` | Spec comportamental medida do AM |
| `docs/rea/measurements.json` | AM × v1 × v2 |
| `docs/rea/AUREA_gap_report.md` | Gaps priorizados + o que foi resolvido |
| `docs/rea/v1_to_v2_action_map.md` | Paridade de funções |
| `docs/rea/effects_inventory.md` | Os 38 efeitos com veredito |
| `docs/rea/CHANGELOG_UI_V2.md` | O que mudou, em linguagem de usuário |
| `docs/rea/ROTEIRO_DE_APROVACAO.md` | Seção 10, preenchida com os números reais |
| **APK `aurea-beta`** | Flavor beta com `ui_v2` ligada, instalável lado a lado |

---

## 10. ROTEIRO DE APROVAÇÃO (para o dono testar e decidir)

Gere este roteiro preenchido. Cada item tem **critério objetivo de aprovação**.

| # | Teste (no AUREA Beta, com o projeto P40) | Aprova se... |
|---|---|---|
| 1 | Rolar e dar fling na timeline | Desliza sem engasgar e desacelera natural |
| 2 | Pinça para zoom na timeline | O ponto sob os dedos fica sob os dedos; sem tremer |
| 3 | Arrastar o playhead rápido | O playhead "cola" no dedo; o preview acompanha (mesmo que em qualidade menor) |
| 4 | Arrastar um clipe até a borda de outro | Encaixa com vibração leve; auto-rola na borda da tela |
| 5 | Aparar a ponta de um clipe | Fácil de pegar a alça na primeira tentativa |
| 6 | Selecionar camada → editar escala | ≤ 2 toques; timeline continua visível o tempo todo |
| 7 | Trocar posição → escala → rotação | 1 toque cada; os keyframes da timeline mudam para os da aba |
| 8 | Arrastar slider e desfazer | O valor não pula ao tocar; 1 desfazer volta o gesto inteiro |
| 9 | Ajuste fino num slider | Afastar o dedo deixa o ajuste fino |
| 10 | Adicionar Blur e animar intensidade | Abre direto nos parâmetros; benchmark ≤ toques do AM |
| 11 | Reordenar e desligar efeitos | Arrastar e olho funcionam de primeira |
| 12 | Abrir curva e dar play | Playhead nunca volta sozinho |
| 13 | Marcar batidas tocando no ritmo e cortar no marcador | Funciona durante a reprodução |
| 14 | Abrir um projeto antigo | Abre idêntico; salvar e abrir na versão normal também |
| 15 | Desligar "Interface nova (teste)" | Volta para a v1 na hora, sem perder nada |

Inclua também a tabela-resumo do benchmark: **tarefa | AM | AUREA v1 | AUREA v2** (toques e segundos).

---

## 11. COMO REPORTAR

- Mantenha uma lista de tarefas visível com as fases (0 a 4) e marque conforme concluir.
- Ao final de cada fase: 5 linhas no máximo (o que foi feito, números-chave, o que bloqueou).
- No fim: link para cada entregável, o APK beta, a tabela antes/depois e **os riscos conhecidos** que restaram. Sem enrolação.
- Se algo nas regras da seção 1 entrar em conflito com uma meta, **a regra vence**: registre o conflito e pergunte.
