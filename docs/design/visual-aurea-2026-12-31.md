# Visual próprio do AUREA (31/12/2026)

Aprovado pelo dono em imagem (`build/pele/4-editor.jpg` a `8-play.jpg`). Muda só o desenho: nenhum
botão saiu do lugar, da ordem ou da função. O Aurea PC e o modo Edição mantêm a interface própria.

- Tokens e formas: `ui/theme/AureaSkin.kt` e `AureaSkin.swift` (tubo, bolinha, folha, poço, raios).
- Tema padrão novo: Noite. Quem já escolheu um tema continua com ele.
- Tubo só no que está ligado ou é a ação principal; disco nos botões soltos das barras.
- Timeline: camadas em folha, um tom da cor do tema por tipo; etiqueta do tempo em tubo com número branco; alças de
  aparar como eram (pílula translúcida com ‹ ›); fundo, etiqueta e ícones saem do tema.
- Marca clara demais (Old Aurea, temas personalizados) escurece no tubo até o branco ficar legível.
- Sem faixas em volta do quadro: na Composição a cor em volta da prévia é a do editor
  (`Engine::set_preview_surround`). Só na tela; a exportação não muda. O modo Edição e o PC ficam como eram.
- Tema em que o painel tem a cor do fundo: a folha clareia um pouco para aparecer.

| | Implementado | Compilado | Visto em execução |
|---|---|---|---|
| Android | sim | sim, com os testes JVM | emulador |
| iOS | sim | não (só checagem estática) | não |
| PC | não muda | sim | não |

## Efeitos, 3D e barra de baixo sem caixas (aprovado: "Pode aplicar")

Referência: `build/fx3d/efeitos-minimalista.jpg` e `build/fx3d/3d-minimalista.jpg` (gerador `build/fx3d/telas2.js`).

- Regra: nada de caixa dentro de caixa. O escolhido é texto claro com a bolinha da marca embaixo.
- Ajuste: nome e valor em texto; embaixo a régua de riscos do app (`FxRuler`) com a agulha na cor do tema;
  ◆ da própria linha na ponta. O dono recusou a linha com bolinha.
- Barra de keyframes sempre à vista no pé do painel (pedido dele): anterior · ◆ · próximo · curva · expressão.
- Efeitos da camada: miniaturas e ajustes na mesma tela; grupos de ajustes viram abas de texto. Segurar e
  arrastar a miniatura muda a ordem. Ocultar, duplicar, mover e apagar ficam no ⋮.
- Adicionar efeito: meia tela com a prévia à vista; tocar experimenta (um passo só de desfazer), "Usar" confirma,
  "Cancelar" tira. Ferramentas de IA e Rotobrush aplicam direto.
- 3D: um painel só (Material, Cor, Imagem, Luz, Partes, Cena; Forma, Animação, Rig e Céu quando o objeto tem).
- Adicionar 3D: fileira de formas desenhadas e "Criar" (Texto 3D, Foto em 3D, Meu modelo, Terreno, Nuvem, Mais).
- Barra de baixo (pedido dele): Forma, Mídia, Áudio, Texto, Elemento, 3D, Câmera 3D, Nulo, Legendas. Presets de
  texto, Desenho e Vetor ficam dentro de Elemento. Escondidos em Personalizar, Câmera e Nulo voltam para as grades.
- PC e modo Edição não mudam (`LocalAureaMin` / `\.aureaMin` só ligam em Efeitos e 3D da Composição).

| Parte | Android | iOS |
| --- | --- | --- |
| Peças | `AureaMinimal.kt` | `AureaMinimal.swift` |
| Efeitos da camada | `EffectsPanel.kt` | `EffectsView.swift` (`minBody`) |
| Adicionar efeito | `EffectMinBrowser.kt` | `EffectMinBrowser.swift` |
| Painel 3D | `Element3DMin.kt` | `Panel3DMin.swift` |
| Adicionar 3D | `Add3DMin.kt` | `Add3DMin.swift` |
| Barra de baixo | `AddLayerPanel.kt`, `AppCustomization.kt` | `AddPanelView.swift`, `AppCustomization.swift` |
| Estado | ver "Verificação" abaixo | implementado e compilado (não visto em aparelho) |

### Verificação

- Android: compilado; 770 testes JVM sem falha. Visto no emulador (30/12): barra, Elemento, Adicionar 3D e "Mais",
  Efeitos (experimentar, usar, ◆, curva, ⋮, desfazer em um passo), painel 3D do cubo em todas as abas, Legendas.
  Terreno e Texto 3D também vistos. Não vistos: Rig e Céu no painel novo.
- Motor: grupo OmegaChrome, 7 testes sem falha (inclui `UndoStepsCountQueuedCommandsRightAway`).
- Aurea PC: compilado; interface própria mantida.
- iOS: `tools/_ios_check.py` sem problema de textos, símbolos e tipos; compilado no IPA da 1.2.7 (2253), no TestFlight interno desde 31/12; não visto em aparelho.

## Ajustes do teste do dono (31/12, build 2254)

- Grade da camada: ferramenta que a camada não tem não guarda lugar; a fileira fecha o espaço (o buraco do Flare 3D).
- Barra de keyframes de Efeitos: ◆ · curva · = · ⋯. O ⋯ abre as opções do efeito (copiar, colar ajustes, duplicar,
  salvar preset, restaurar, ocultar, mover, detalhes, remover). Ir ao keyframe do lado saiu: é dos ⏮ ⏭ do transporte.
  O ⋯ da barra de cima vale para todos os efeitos.
- Um ◆ só em Efeitos: o da barra de baixo, para a linha tocada. As linhas não têm mais o seu; o ajuste com keyframe
  vem com o nome na cor da marca. No 3D, que não tem essa barra, o ◆ da linha continua.
- Marcar o instante: marcador de página no lugar do pino.
- Transporte: 7 botões, com o ▶ no meio. O painel de vista foi para o canto de cima da prévia, onde a coluna dele
  abre; volta para a barra em Ajustes › Personalizar o app.
- Camadas da timeline: linha de 34 e barra de 29 (eram 28 e 23).
- Cores das camadas ("Cor do app", escolhida entre cinco versões): as cores vivas por tipo saíram. Cada tipo é um
  claro/escuro da marca do tema (OKLCH), com nome e símbolo em branco (contraste ≥ 4,5); nulo e ajuste são quase
  cinza. Trocar o tema troca as camadas. `AmClipColors` nas duas plataformas, os mesmos números.
- Android e iOS no mesmo trabalho. Android: visto no emulador. iOS: checagem estática; não visto em aparelho.
