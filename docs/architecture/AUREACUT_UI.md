# AUREACUT: a interface de corte rápido

Terceira interface do projeto (`kUiModeCut = 3`), entre Composição (0) e Edição (2) no seletor de Novo projeto e em
Ajustes do projeto. Fica gravada no projeto. O comportamento segue o de um editor de corte de celular
(`docs/parity/capcut-edit-ui-20261115.md`); visual, ícones e textos são do AUREA. Nada foi copiado de outro aplicativo.

A tela, a linha do tempo, os painéis e os controles são próprios. O que é compartilhado: o motor, o estado do projeto
(`EditorStore` / `AureaModel`), catálogos e leitores sem tela, e a tela de exportação, que é do app inteiro.

## Regras no motor (`engine/src/engine/EngineCut.cpp`)

| Função | O que faz |
|---|---|
| `cut_prepare` | Garante a trilha principal e a duração no fim do conteúdo, sem passo de desfazer |
| `cut_insert_main` | Mídias entram na emenda mais perto do cabeçote; o resto abre espaço |
| `cut_to_overlay` | O clipe sobe para uma camada e a trilha fecha o buraco |
| `cut_place` | Move, estica ou troca de faixa; `laneOf` 0 = a própria ou a primeira livre, −1 = faixa nova |
| `cut_duplicate` | Cópia encostada no original |
| `cut_backdrop` | Cópia muda do clipe no fundo da pilha (fundo desfocado); segue o corte e sai com ele |
| `CutFollowScope` | "Vincular": texto, figurinha e camada acompanham o clipe de baixo. Som não acompanha |

A interface não chama `cut_prepare` durante uma importação: o primeiro arquivo viraria a trilha principal e a ordem
escolhida se perderia.

## Telas

| Parte | Android (`cut/`) | iOS (`engine/platform/ios/app/`) |
|---|---|---|
| Modelo da linha do tempo | `CutModel.kt` | `CutModel.swift` |
| Estado de tela e painéis | `CutState.kt` | `CutState.swift` |
| Peças (régua, abas, chaves, cor) | `CutControls.kt`, `CutIcons.kt` | `CutControls.swift`, `CutIcons.swift` |
| Linha do tempo | `CutTimeline.kt` | `CutTimeline.swift` |
| Prévia e alças | `CutStage.kt` | `CutStage.swift` |
| Tela e barra de ferramentas | `CutScreen.kt`, `CutDock.kt` | `CutScreen.swift`, `CutDock.swift` |
| Velocidade, volume, animação, máscara, transformar, mistura | `CutPanels.kt` | `CutPanels.swift` |
| Efeitos, filtros, ajustes, transições | `CutLooks.kt` | `CutLooks.swift` |
| Texto | `CutText.kt` | `CutText.swift` |
| Mídia, som, voz, figurinhas, legendas, formato, fundo, projeto | `CutAdd.kt` | `CutAdd.swift` |

Textos: `strings_aureacut.xml` nos oito idiomas; os do iOS saem deles por `tools/_ios_strings.py`.

## Decisões

- A barra de baixo cria quando nada está escolhido e mostra só o que serve ao clipe escolhido.
- O painel ocupa o lugar da linha do tempo; ✓ e o Voltar fecham um de cada vez.
- Cada arrasto é um passo de desfazer. Criar camada e efeito juntos também é um passo só.
- Ajustar abre direto nas réguas; sair sem mexer desfaz o que foi criado.
- A emenda encostada no clipe escolhido some, porque ali ficam as alças.
- Câmera, luz, 3D e partículas aparecem na linha do tempo; as ferramentas delas ficam na Composição (botão próprio).
- A prévia nunca sai do lugar na árvore da tela: a tela cheia só esconde o resto. Mudar a superfície de pai deixava a
  imagem esticada.
- Com o painel Máscara aberto, os dedos movem, giram e ampliam a máscara; fora dele, o clipe.
- Figurinha de emoji vira imagem (512 px, desenhada com a fonte do sistema), porque o texto do motor não tem emoji colorido.
- As transições têm uma aba Básicas (esmaecer, zoom, deslizar, girar); a prévia toca só a emenda e para.
- A música entra até o fim da trilha principal (`cut_place` com `restack`), senão uma faixa de 4 minutos esticaria um
  vídeo de 15 segundos. Narração e som extraído entram inteiros. Depois, a alça estica à vontade.
- A transição de um corte não muda a lista de camadas: painel e emenda releem pela revisão do modelo
  (`EditorStore.modelRevision`, `status.modelRevision` no iOS).
- O fundo desfocado nasce sem as máscaras do clipe, para cobrir o quadro inteiro.
- Celular deitado (altura abaixo de 520): a prévia fica à esquerda e a edição à direita. Tablet deitado: o painel abre ao
  lado da prévia e a linha do tempo continua embaixo.

## Situação em 28/12/2026

| | Implementado | Compilado | Validado em execução |
|---|---|---|---|
| Motor | sim | sim (Windows e Android x86_64) | 12 testes de `CutMode` e 22 de `UiMode`, sem falha |
| Android | sim | sim (debug x86_64) | emulador API 35, em pé e deitado, inglês e português |
| iOS | sim | **não**: falta o Xcode; só leitura e revisão do código | não |
| Aurea PC | mesmas telas Kotlin | sim (`compileKotlin`) | não |

Testado no emulador: criar o projeto, mídia, cortar, aparar, arrastar, excluir fechando o buraco, desfazer, sobreposição,
congelar, reverso, substituir, velocidade, animação, filtros, ajustes, efeitos, máscara, chroma, remover fundo (abre; sem
pessoa no vídeo de teste), texto, figurinhas, música, volume, batidas, legendas com fala, transições, proporção, fundo,
quadro-chave, tela cheia e exportação completa (1080×1920, 16,4 s, com som).

Não testado: gravação de voz com microfone, pinça de zoom com dois dedos, tablet e aparelho físico.
