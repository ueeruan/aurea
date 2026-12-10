# AUREA v1 — mapa da arquitetura (Fase 0 da UI v2)

Mapa feito em 10/12/2026 só por leitura de código, no commit `ad7d346c` (branch `claude/aurea-1.1.6`). Nada foi executado nem medido. Os números de desempenho entram depois, em `measurements.json` → `aurea_v1`.

Prefixos dos caminhos:
- **A** = `android/app/src/main/java/com/aurea/aurea/`
- **E** = `engine/`
- **I** = `engine/platform/ios/app/`

## Resumo

| Pergunta | Resposta |
|---|---|
| Stack da UI | Jetpack Compose (Android) e SwiftUI (iOS). Timeline num `Canvas` único, sem listas aninhadas. |
| Render do preview | `SurfaceView` (Android) e `CAMetalLayer` (iOS), com o motor C++ numa thread própria (Vulkan / Metal). Nenhum pixel passa pela UI. |
| Quantas timelines | **Duas.** A **Edição** (`UI_MODE_EDIT`, `A\editor\StudioTimeline.kt`) e a **Composição** (`A\editor\timeline\Timeline.kt` + `TimelinePainter.kt` + `TimelineController.kt`). O modo fica gravado no projeto. |
| Inspetor gerado de schema? | **Em parte.** O motor tem um descritor rico (`ParamSpec`), e as linhas de efeito são geradas dele. Transformar, Borda/Sombra, Curva e outros são painéis escritos à mão. |
| Quantos efeitos | **Centenas, não 38** (cerca de 350 `EffectInfo`; 355 entradas em `EffectsHuman.kt`). O número exato depende de rodar o registro (há variantes ocultas e aposentadas). |
| Undo | No motor C++, por snapshot. **Um arraste de slider já gera 1 passo** (grupo por gesto). |
| Formato de projeto | `.aurea` em seções versionadas com checksum e migrações; gravação atômica com `.bak`. |
| Feature flags | Não há sistema genérico. O precedente mais próximo é o modo de UI por projeto. |

## 1. Timeline

### 1.1 Estrutura
- **Edição:** um `Canvas` (`A\editor\StudioTimeline.kt:604-920`) desenhado por `drawStudio` (`:1014-1101`). Por cima há uma camada de `Box` de semântica: o olho de cada faixa (`:937-964`) e um `StudioClipTarget` por clipe (`:970-991`).
- **Composição:** um `Box` com `drawBehind { painter.draw }` e dois `pointerInput` (`A\editor\timeline\Timeline.kt:178-191`).
- **Rolagem:** não há `LazyColumn`/`LazyRow` nem rolagem aninhada. Horizontal e vertical são manuais (`view.scrollFrames`, `view.scrollY`).
- `EditorTimelineRefresh.kt` é só uma flag que liga o pintor "Omega" na Composição.

### 1.2 Gestos (Edição)

| Gesto | Comportamento hoje | Onde |
|---|---|---|
| Detector | Um laço `awaitEachGesture`. Folga = `touchSlop` do sistema (3 dp no mouse). | `StudioTimeline.kt:727`, `:733` |
| Trava de eixo | **Não existe**: X e Y andam juntos. | `:898-901` |
| Fling | **Não existe** na Edição. Na Composição a inércia do scrub foi removida (`startScrubFling` sem uso); só a rolagem vertical tem fling. | `TimelineController.kt:1653-1675`, `:2431` |
| Pinça | `calculateZoom`. O centroide é calculado mas **não serve de âncora** no celular (o zoom gira em torno do centro/cabeçote). A pinça também faz scrub a cada evento. Âncora só no PC (`zoomAt`). A Composição também não tem âncora. | `:880-887`, `:401-406`; `TimelineController.kt:1715-1727` |
| Mover clipe | Exige **segurar o tempo do toque longo**. Arrastar antes vira scrub. | `:816-838` |
| Aparar | A alça responde logo, mas só no clipe selecionado. Chama o motor **de forma síncrona a cada passo**, com nova tentativa pela metade se ele recusa. | `:804-813`, `:500-528`; `EditorStore.kt:5464-5571` |
| Encaixe | Alcance de 9 dp convertidos em quadros. Alvos: cabeçote, 0, marcadores e bordas de todas as camadas, indexados uma vez por arrasto. | `:476`, `:654-662`; `StudioTimelineParts.kt:20-42` |
| Auto-rolagem | Zona de 44 dp, até 9 dp por quadro (`withFrameNanos`). | `:585-600` |
| Háptico | `TextHandleMove` ao encaixar; `LongPress` ao pegar um clipe. | `:495`, `:666`, `:851` |
| Medidas | Tesoura 7 dp; losango 0,8 × 14 dp. | `:421`, `:641` |

### 1.3 Desenho

**Redesenho:** no celular, o Canvas inteiro é redesenhado a cada quadro tocando ou no scrub. Os motivos: `scrollFrames = playhead` (`:429-431`) e `drawStudioClip` lê `store.playhead` (`:1173`). O cabeçote usa o quadro inteiro, não o `playheadSmooth`, então a faixa anda aos saltos.

**Alocações dentro do draw:**
- `Path` por losango (`:1184`), marcador (`:1096`) e clipe de imagem (`:1148`);
- `Brush.horizontalGradient(listOf(...))` por faixa (`:1061`);
- `Stroke` por traço de ícone (`:996`) e `Pair` em `studioLook` (`:1132`).

**Texto medido no draw:**
- O nome de cada clipe (`:1009`). A largura muda quando o clipe passa pela borda esquerda (`:1166`), o que derruba o cache de 64 do `rememberTextMeasurer` (`:379`).
- O relógio do cabeçote, todo quadro (`:1116`).

**Culling:** existe por faixa (`:1033`), por clipe (`:1131`) e por losango (`:1181`).

**Losangos:** aparecem os de todos os clipes e de todas as trilhas visíveis, não só os do parâmetro ativo (`:1169-1187`; filtro em `StudioKeys`, `:154-169`).

**Miniaturas (Edição):**
- Pedidas dentro do draw (`:1146-1157`) → `EditWaveCache.thumbnail` → `ThumbnailCache.get` (`EditorStore.kt:13718-13731`).
- Em falta de cache: **JNI síncrono `queryThumbnail` + `Bitmap.createBitmap` na thread da UI**.
- O quadro pedido não é arredondado e muda a cada passo de zoom; não há limite por quadro.
- A Composição limita a 6 por quadro (`TimelinePainter.kt:231`, `:2276`); o iOS, a 12.

**Onda de áudio:**
- `EditWaveCache.get` (`StudioTimelineParts.kt:116-130`) chama `queryWaveform` por **JNI síncrono dentro do draw**.
- Repergunta a cada degrau de zoom (meia oitava, `TimelineMath.kt:491-496`) ou quando a janela muda.
- Depois desenha um `drawLine` por balde, até 4096 (`:87-94`).

### 1.4 Laço de estado
A cada vsync, na thread da UI: `readStatus`, `playheadPrecise` e `publish` (`EditorStore.kt:1848-1857`). O detalhe e o inspetor são lidos a 10 Hz tocando ou no scrub, e os efeitos a 5 Hz (`:2012-2034`).

## 2. Preview

- **Superfície:** `SurfaceView` em `AndroidView` (`EditorScreen.kt:1091-1111`) → `EditorStore.attachSurface` (`:1528`) → motor (`AureaEngine.kt:15-25`), com thread de render e swapchain Vulkan próprias.
- **Scrub:** `scrubStart/To/End` (`EditorStore.kt:6377-6399`). `scrubTo` ignora o mesmo quadro.
- **No motor:**
  - Durante o scrub, um quadro fora do cache sai em **rascunho** (`Engine.cpp:14760-14772`).
  - O decoder em modo `Scrub` vai direto ao quadro, sem buscas especulativas (`:15256-15260`).
  - Arrastar slider abre um grupo de undo (`interactionDepth_`, `:24454-24463`), e o motor também desenha rascunho (`Engine.hpp:3360`).
- **Fila de comandos:** FIFO, drenada inteira (`Engine.cpp:14694-14723`). O "último vence" acontece de fato (o render desenha o estado atual), mas não há cancelamento explícito.
- **Vigia:** um scrub parado por mais de 1,5 s fecha e pausa (`EditorStore.kt:1930`).

## 3. Quem move o cabeçote (hipótese 6)

**Fonte da verdade:** `publish` adota o cabeçote do motor (`EditorStore.kt:1976-1977`), com trava de 2 s após `seek` (`:1308-1311`). O motor faz laço na área de trabalho ou no Pre Render (`Engine.cpp:18562-18574`) e limita a reprodução ao conteúdo (`:18543-18557`).

**Chamadas de `seek` fora do dedo e do relógio:**
- **Timeline:** régua, toque em losango e fim de arrasto com auto-rolagem (o cabeçote salta para o novo meio: `StudioTimeline.kt:915`).
- **Painéis:**
  - `CurvePanel.kt:773-790` (‹ ›, pausa antes)
  - `TransformPanel.kt:439/442`
  - `TextAnimSection.kt:719-720`
  - `SpeedAudioPanels.kt:618/630`
  - `TrackingPanel.kt:462/467/753`
  - `CaptionListTab.kt:171/251` e `CaptionTranscriptTab.kt:69`
  - `TransitionLibrary.kt:279`
  - `EditorScreen.kt:1034`

**Veredito no código:** nada força o cabeçote para dentro do trecho entre keyframes. `followGraphPlayhead` (`CurvePanel.kt:673-676`, `:2048-2057`) troca o **trecho escolhido**, não o cabeçote, e só com a reprodução parada. O iOS é igual (`I\AnimationTools.swift:1786-1788`, `:2059-2065`).

**Candidatos para o "vai e volta" que o usuário vê** (a confirmar no aparelho):
1. `TrackGraph.kt:108-115`: a janela do gráfico pula meia largura quando o cabeçote sai dela. É só visual, mas parece um "volta".
2. Na Composição, `view()` alterna entre o cabeçote fracionário e o inteiro quando a diferença chega a 1,5 quadro (`TimelineController.kt:257-261`), e o motor limita o adiantamento a ±1,5 (`Engine.cpp:16864-16877`). Com o render atrasado, a faixa volta ao quadro inteiro.
3. Com a curva aberta há mais consultas ao motor na thread da UI (`queryDetail`/`keyframeNavigation` a 10 Hz, `CurvePanel.kt:677-690`, `:793-800`), disputando o lock do render.

## 4. Inspetor de parâmetros

**Montagem:**
- Enumeração de painéis em `A\editor\panels\Panels.kt:44-80`; o `when` que monta cada um em `:200-237`; título em `SectionTopBar.kt:19-33`.
- Painel da camada: grade de botões por tipo (`LayerPanel.kt:298`, `layerPanelSpec` `:200`).
- A Edição tem painéis próprios (`StudioPanels.kt:171,268`).

**Cobre a timeline? Sim.** O inspetor é `overlay` (`EditorLayout.kt:28`, `over()` `:193-197`). Fica à vista só uma "faixa de foco": régua 42 + linha da camada 32 + folga 10 dp (`:101-117`).

**O preview redimensiona?** Do painel da camada (Dock, 200 dp) para um inspetor, sim: a zona vira `368 + foco` e o preview vai para o automático (`:85`, `:176`, `:185-187`). Entre seções, não (`min(zona, panelMax 440)`, `:95`, `:208`).

**Toques até editar Escala:** 3. Tocar na camada → Transformar → aba "Escalar". Com a aba lembrada (`rememberSaveable`; o padrão é Mover, `Panels.kt:112`), cai para 2. Alternativa: pinça no palco (`Stage.kt:1229`).

**Abas por parâmetro:** existem. Transformar usa `TransformTab` (`TransformPanel.kt:93-106`); o componente genérico é `ParamTabs` (`PanelChrome.kt:249`). Efeitos usam seções (máximo 7) mais "Avançado".

**Diálogos modais:**
- teclado numérico (`A\ui\ds\NumericKeypad.kt:170`);
- cor, em balão ou tela cheia (`Panels.kt:239-249`);
- menu do parâmetro por toque longo (`EffectsPanel.kt:927-944`);
- expressão (`ExpressionSheet.kt`);
- catálogo de efeitos (`Dialog` de tela cheia).

### 4.1 Controles

| Item | Hoje | Onde |
|---|---|---|
| Slider dos efeitos | Régua `FxRuler`. Arrasto **relativo** (o toque não pula o valor), dedo para a esquerda aumenta, com arremesso. O motor ainda declara `ParamControl::Slider` como "valor absoluto na posição do dedo": diverge do Android. | `A\ui\ds\EffectsControls.kt:304-345`, `:425`; `E\include\aurea\effects\Parameter.hpp:131-139` |
| Modo fino | Dois dedos = 1/10; arrasto lento = 1/4. | `ParamRowMath.kt:12` |
| Ímã | Gruda no 0, no padrão e na origem, com vibração. | `ParamRowMath.kt:102-112` |
| Duplo toque reseta | **Não existe.** Reset por toque longo → "Redefinir", ou ⋮ → "Restaurar padrão". | `EffectsPanel.kt:939`, `:989`, `:1004` |
| Número arrastável | Só no PC (`MouseScrub`). No celular, tocar abre o teclado. | `PropertyControls.kt:362-385`, `:574` |
| Expressões no teclado | Sim: × ÷ + −, "1:30", "50%". Respeita `hardMin`/`hardMax`. | `NumericKeypad.kt:81-87` |
| Botão de keyframe | ◆ no trilho esquerdo, com 3 estados (None / Animated / KeyHere). Age sobre a **linha selecionada**, não a tocada. Segurar apaga todas as marcas. | `PanelChrome.kt:172`, `:459`; `PropertyControls.kt:129`; `EffectsPanel.kt:668-679` |
| Anterior/próximo | Só no ⋯ do Transformar, no `TextAnimSection` e na curva. **Não existe nos efeitos.** | `TransformPanel.kt:438-443` |
| Editor de curva | `CurvePanel.kt`. Exige ≥ 2 keyframes e **substitui** o inspetor. | `PanelChrome.kt:461,568,705` |

**Kit de controles:** existe um kit comum em `A\ui\ds\` (`PropertyControls.kt`, `EffectsControls.kt`, `ParamRowMath.kt`), mas convivem **duas gerações de linha**:
- `PropertyRow` (redesenho de 29/09);
- `FxRuler`/`FxParamLabel` (visual 1.0.8).

Painéis escritos à mão: Transformar, `BorderShadowPanel.kt` (1473 linhas), `CurvePanel.kt`, `ColorToolsPanels.kt`; ferramentas próprias por efeito em `EffectsPanel.kt:1488-1502`.

## 5. Efeitos

- **Registro:** `register_builtin_effects` (`E\src\effects\builtin\MotionTileEffect.cpp:541-702`), distribuído por 120 `.cpp`; chaves em `E\include\aurea\effects\EffectRegistry.hpp`.
- **Descritor:** `ParamSpec` (`Parameter.hpp:148`) traz tipo, faixa do slider, faixa digitada, padrão, unidade, flags, seção, dica, controle, passo, origem, `enabledBy` e `visibleIf`; o resolvedor é `resolve_control` (`:493`).
  - Ponte: `EffectParamRow` (`E\include\aurea\bridge\BridgePods.hpp:516`, `Engine.cpp:18277`); espelho Kotlin em `A\engine\EnginePods.kt:784`; iOS em `engine/platform/ios/bridge/AureaEngine.mm:674-708`.
  - **Já é praticamente o `ParamSpec` que o prompt pede.**
- **Camada humana (fora do motor):**
  - Kotlin: `EffectsHuman.kt:14-99`, com parâmetros principais, rótulos e escala por hash FNV da chave; padrão = 5 principais, ou tudo se houver até 6.
  - iOS: duplicada à mão em `I\EffectsHuman.swift` (3356 linhas) e `I\EffectI18nTable.swift`. É candidata a subir para o motor, para os dois lados lerem a mesma tabela.
- **Schema JSON** separado para luz e material: `E\include\aurea\ui\BuiltinPropertySchema.hpp`.
- **Shaders:** `E\shaders\effects\` (288 arquivos).
- **Neutralidade:**
  - Existe o gancho `Effect::is_identity` (`Effect.hpp:690`), implementado em cerca de 97 arquivos.
  - **Não há teste genérico** "padrão desligado == entrada" que percorra o registro. Os testes de registro só conferem faixas e enums (`E\tests\test_render.cpp:~1030-1085`); os de neutralidade são pontuais.
- **Adicionar efeito:** `A\effects\EffectPicker.kt:166` (`Dialog` de tela cheia). Tem busca, recentes, favoritos (`EffectPrefs.kt`), categorias, miniaturas animadas e variações.
  - **Depois de adicionar, o painel não abre nos parâmetros:** `EffectsPanel.kt:618-621` chama `addEffect` e fecha. O comentário em `:327` diz o contrário; confirmar no aparelho.
- **Pilha:**
  - reordenar por toque longo ou alça ≡ (um comando só);
  - olho para ligar/desligar, e "Ligar/Desligar todos";
  - deslizar para apagar, com Desfazer;
  - um efeito aberto por vez (`FxSettingsOverlay`, `:1530`);
  - seções recolhíveis.

## 6. Undo/redo

- **Motor:** snapshot da composição (`E\include\aurea\command\History.hpp`, `E\src\command\History.cpp:109-135`), com 1000 passos e 64 MB; também há `merge_since`.
- **Kotlin:** `beginGesture`/`endGesture` (`EditorStore.kt:4867-4881`) envolvem o gesto.
- **Resultado:** um arraste de slider, arremesso incluído, gera **1 passo** (`EffectParamRows.kt:317,338`; `EffectsControls.kt:312,422`). A folha de cor mantém um passo aberto até fechar.

## 7. Formato de projeto (regra 1.2)

- **Contêiner por seções:** `E\include\aurea\project\Serialization.hpp:1-60`, `E\src\project\Serialization.cpp`.
- **Versionamento:** cada seção tem versão e checksum. A timeline está na versão 79–85. Há migrações por seção (`.cpp:4156`, `:4498-4515`, `:4783`), o aviso `olderFormat` e o erro `ERR_NEWER` (`A\state\ProjectFile.kt`).
- **Backup:** gravação atômica com `.bak` (`E\src\project\FileIO.cpp:170-201`). Pacotes `.aureaproj` e `.aureabackup` em `ProjectPackage.cpp`.
- **Consequência para a v2:** se a UI v2 só trocar a interface, o formato não muda. O **modo de UI por projeto** (`UI_MODE_COMPOSITION`/`UI_MODE_EDIT`, `EditorStore.kt:10284-10315`) mostra que estado de interface já é gravado no projeto. A flag `ui_v2` **não** deve ir para lá: deve ficar no aparelho, para a v1 abrir o mesmo projeto.

## 8. Build

- **buildTypes** (`android/app/build.gradle.kts:221-272`): `release`, `debug` (`.debug`), `uiTest` (`.uitest`, é o `testBuildType`) e `alpha` (`.alpha`, "Aurea Alpha").
- **Sem productFlavors.** `-PaureaStore=play|sideload` troca o applicationId.
- **BuildConfig:** `PLAY_STORE`, `AUREA_BETA_MIGRATION`, `AUREA_DISCOVERY_*`.
- **Decisão do dono (10/12):** criar um flavor `beta` novo (`.beta`, "AUREA Beta"), separado do alpha. Como hoje não há flavors, criar a primeira dimensão muda o nome de todas as tasks (`assembleRelease` → `assembleProdRelease`…). Isso afeta scripts de release e CI e precisa ser feito com cuidado (ou com `missingDimensionStrategy` e um flavor `prod` padrão).

## 9. iOS

| Parte | Arquivos |
|---|---|
| Timeline (Edição) | `I\StudioTimeline.swift` (`StudioLanes` `:215`, `StudioCanvas` `:738`), `I\StudioView.swift` |
| Timeline (Composição) | `I\TimelineView.swift` (Canvas `:510`, gestos UIKit `TimelineGestureSurface` `:2960`), `I\TimelineMath.swift`, `I\TimelineModel.swift` |
| Preview | `I\PreviewMetalView.swift` |
| Cabeçote | `AureaModel.swift:532-542` (`PlayheadClock`) |
| Inspetor e controles | `I\EffectsView.swift`, `I\DesignSystem.swift` (`FxRuler` `:2515`, `AureaSlider` `:2437`, `PanelFrame` `:1943`, `LeftRail` `:1270`), `I\EditorLayout.swift`, `I\TransformView.swift`, `I\LayerPanelView.swift`, `I\EffectsBrowser.swift`, `I\StudioPanels.swift`; teclado `I\Sheets.swift:598`; curva `I\AnimationTools.swift:1636` |

É a mesma arquitetura (Canvas SwiftUI único). As diferenças:
- **Gestos:** `DragGesture(minimumDistance: 0)` com `MagnificationGesture` simultâneo, também sem âncora (`:392-415`); toque longo de 0,4 s (`:425`).
- **Seguir o cabeçote:** feito por `.onChange(of: frame)` → `@State scrollFrames` (`:816`, `:295-299`). Isso reavalia o corpo duas vezes por quadro e refaz `clipPaints` a cada quadro.

## 10. Suspeitos de lentidão (a confirmar com medição)

1. **Miniaturas da Edição:** JNI síncrono + `createBitmap` dentro do draw, sem limite por quadro e com quadro não quantizado (`StudioTimeline.kt:1146-1157`; `EditorStore.kt:13721-13730`).
2. **Canvas inteiro a cada quadro no celular,** andando por quadro inteiro (`:429-431`, `:1173`).
3. **Um `StudioClipTarget` por clipe** com `derivedStateOf` lendo `scrollFrames`: recompõe e refaz o layout de N caixas por quadro (`:972-977`, `:962`).
4. **Texto medido no draw** com largura variável, mais o relógio todo quadro (`:1009-1011`, `:1166`, `:1116`).
5. **Alocações no draw** (`Path`, `Brush`, `listOf`, `Stroke`).
6. **Onda por JNI no draw** a cada degrau de zoom, até 4096 `drawLine` (`StudioTimelineParts.kt:82-94`, `:116-130`).
7. **Aparar chama o motor de forma síncrona a cada passo,** e a auto-rolagem repete isso todo quadro.
8. **Gestos:** mover exige segurar; pinça sem âncora e com scrub; sem trava de eixo; sem inércia.
9. **Curva aberta:** consultas ao motor a 10 Hz no mesmo lock do render.
10. **Laço de estado na thread da UI a cada vsync** (`EditorStore.kt:1848-1857`, `:2012-2034`).

## 11. Hipóteses do prompt × código

| # | Hipótese | No código |
|---|---|---|
| 1 | Painel cobre a timeline | **Confirmada**: overlay com faixa de foco de 84 dp. |
| 2 | ≤ 2 toques até o parâmetro, abas | Hoje são **3** (2 com aba lembrada). Abas já existem no Transformar. |
| 3 | Aba ativa filtra keyframes | **Não acontece**: a timeline mostra os losangos da camada inteira. |
| 4 | ‹◆› ◆ ∿ ↺ em posição fixa | ◆ e Curva ficam fixos no trilho. ‹ › só no ⋯ do Transformar, e não há ↺ por duplo toque. |
| 5 | Altura do painel constante | Constante entre seções; **muda** do Dock (200 dp) para o inspetor. |
| 6 | Curva força o cabeçote | **Não encontrado no código**; três candidatos visuais listados na seção 3. Medir no aparelho. |
| 7 | Lentidão por redesenho e alocações | **Coerente com o código** (seção 10), exceto "rolagem aninhada", que não existe. |
| 8 | Neutralidade dos efeitos | Não há teste genérico; precisa ser criado antes de afirmar. |
