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
