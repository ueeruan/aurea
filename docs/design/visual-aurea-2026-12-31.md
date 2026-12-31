# Visual próprio do AUREA (31/12/2026)

Aprovado pelo dono em imagem (`build/pele/4-editor.jpg` a `8-play.jpg`). Muda só o desenho: nenhum
botão saiu do lugar, da ordem ou da função. O Aurea PC e o modo Edição mantêm a interface própria.

- Tokens e formas: `ui/theme/AureaSkin.kt` e `AureaSkin.swift` (tubo, bolinha, folha, poço, raios).
- Tema padrão novo: Noite. Quem já escolheu um tema continua com ele.
- Tubo só no que está ligado ou é a ação principal; disco nos botões soltos das barras.
- Timeline: camadas em folha, uma cor por tipo; etiqueta do tempo em tubo com número branco; alças de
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
| Estado | ver "Verificação" abaixo | implementado; só checagem estática (não compilado, não visto em aparelho) |

### Verificação

- Android: compilado; 770 testes JVM sem falha. Visto no emulador (30/12): barra, Elemento, Adicionar 3D e "Mais",
  Efeitos (experimentar, usar, ◆, curva, ⋮, desfazer em um passo), painel 3D do cubo em todas as abas, Legendas.
  Terreno e Texto 3D também vistos. Não vistos: Rig e Céu no painel novo.
- Motor: grupo OmegaChrome, 7 testes sem falha (inclui `UndoStepsCountQueuedCommandsRightAway`).
- Aurea PC: compilado; interface própria mantida.
- iOS: `tools/_ios_check.py` sem problema de textos, símbolos e tipos; compilação pelo IPA da 1.2.7 (2253).
