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

## O que ficou de fora (e por quê)

- **Auto-rolagem sem mover o playhead:** na Composição a vista é o próprio playhead, que fica fixo no meio. Separar os dois muda a timeline inteira. Está registrado como conflito em `AUREA_gap_report.md` e espera decisão do dono.
- **Teste "playhead monotônico":** depende do item acima.
- **Timeline só com os keyframes do parâmetro ativo:** todo painel precisa avisar qual controle está em uso, e hoje nenhum avisa.
- **Teclado numérico sem diálogo:** não feito.
- **‹ › entre keyframes nos efeitos:** não feito.
- **Qualidade total ≤ 150 ms depois do gesto (motor C++):** não feito.
- **Teste de neutralidade de todos os ~350 efeitos:** não feito.
- **Hápticos no limite do valor e no encaixe do centro:** não feito.
- **Olho do cabeçalho:** pelo código, a área de toque já tem 36 × 32 dp. Os 24,8 × 21,3 dp medidos são do desenho. A linha tem 32 dp, então 44 dp de altura invadiria a linha vizinha.
- **`effects_inventory.md`:** não escrito.

## Validação

- **Android:** `compileBetaKotlin` passou em todos os itens. `testUiTestUnitTest` passou (`UiV2GesturesTest` e `TimelineOmegaTest`). `assembleBeta` x86_64 gerou o APK, instalado no emulador. Medidas em `measurements.json` → `aurea_v2`.
- **iOS:** nada compilado nem executado. Este PC é Windows. Precisa de Xcode e de um aparelho ou simulador.
- **Aparelho físico:** não testado.
