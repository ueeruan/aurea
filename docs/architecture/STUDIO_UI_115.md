# Interface de Edição (1.1.5)

A segunda interface do editor, ao lado da Composição (0). `uiMode = 2`, gravada no projeto pelo
motor. Escolhida ao criar o projeto ou em **Ajustes do projeto → Edição → Interface**; a saída também
fica no menu ⋯ da própria interface. Trocar de interface não converte nenhuma edição.

Nasceu como "Estúdio" e, por pedido do usuário em 07/12/2026, tomou o lugar e o nome da Edição antiga
(`uiMode = 1`, trilha principal magnética e Dock), que foi removida. O código mantém o prefixo `Studio`.

Projeto salvo na Edição antiga abre aqui: ao ler o arquivo, `retire_legacy_edit` troca 1 por 2 e grava
em cada camada o olho, o mudo e o solo que eram da faixa. O ímã só fica ligado se a pessoa já o usava.
Saíram com ela: travar faixa, marcas de entrada e saída, inserir/sobrepor e as ferramentas ripple, roll,
slip e slide.

Especificação feita por leitura estática (REA/JADX + aapt2) de um editor móvel de referência; nada
foi executado, então gestos e animações são inferidos das classes e layouts. Código, ícones e
textos são do AUREA. Resultados brutos só em `build/reference/ui2*`.

## Estrutura da tela (de cima para baixo)

| Parte | Medida | Conteúdo |
|---|---|---|
| Barra do projeto | 50 dp | ✕ · resolução (abre exportação/ajustes) · ⋯ · Exportar |
| Barra da camada (substitui a de cima com camada escolhida) | 50 dp | ‹ · nome (toque renomeia) · vincular a pai · desfoque de movimento (0/90/180/270/360) · 3D |
| Barra do painel (substitui com painel aberto) | 44 dp | ‹ · título · 3D |
| Prévia | resto | palco do AUREA; vazio = "adicione mídia" |
| Reprodução | 40 dp | esq.: desfazer, refazer, qualidade da prévia · centro: quadro anterior, tocar, próximo · dir.: agrupar (seleção múltipla), grade, marcador |
| Níveis do grupo | 40 dp, só dentro de grupo | Principal · Nível 1 · Nível 2… |
| Faixas | resto/256 dp | régua 46 (só do começo ao fim do projeto; traço longo 13, curto 6), tempo mm:ss:qq no meio interrompendo o cabeçote; linhas de 36 + 4 de respiro; aba do olho (38) à esquerda; alça de três traços (40) à direita |
| Edição rápida da camada | 44 dp, flutuante | subir, descer ∣ cortar início, dividir, cortar fim ∣ duplicar, excluir. Com o cabeçote FORA da camada, o miolo vira "trazer até aqui" e "esticar até aqui" |
| Rodapé | 86 dp, sempre | caixas de adicionar (68×76, nome dentro) / ferramentas da camada |

## Adicionar (sem camada escolhida)
Mídia, Música (some dentro de grupo), Fx (camada de ajuste), Texto, Formas, Modelos, Partículas, Nulo,
Câmera, Sobreposições (entram em Tela), Sons. Com uma câmera no projeto, a prévia mostra "Vista 3D".

## Ferramentas por tipo de camada (ordem exata)
- Áudio: Substituir, Suavizar (fade), Volume
- Ajuste: Fx, Mesclagem, Agrupar
- Foto: Transformar, Fx, Preset, Recorte, Substituir, Mesclagem, Agrupar
- Vídeo: Transformar, Fx, Preset, Recorte, Substituir, Velocidade, Separar áudio (fora de grupo), Volume, Interpolar, Mesclagem, Agrupar
- Texto: Editar, Animação, Transformar, Fx, Preset, Mesclagem, Agrupar (texto 3D também tem Animação)
- Forma: Editar, Transformar, Fx, Preset, Mesclagem, Agrupar
- Grupo: Entrar, Desagrupar, Transformar, Fx, Preset, Mesclagem, Volume, Agrupar
- Nulo e câmera: Transformar, Fx, Preset, Agrupar
- Partículas: Editar, Transformar, Agrupar
- Depois dessas, só do AUREA: Edição automática e Congelar (vídeo), Filtros e Ajustar (camadas com
  imagem), Transições (vídeo, foto e grupo), Cor, Lente e Máscara
- Agrupar some quando o projeto já está no 5º nível.

## Painéis
- **Transformar**: abas Posição, Escala (com elo X/Y), Rotação, Inclinação, Âncora. Réguas de
  arrastar (uma por eixo; Z com 3D ligado) e valor tocável. Barra: desfoque de movimento · curva +
  keyframe · restaurar.
- **Fx**: lista dos efeitos da camada (expandir, arrastar, olho, ⋯ copiar/excluir) e botão "+" de
  40 dp. Efeito aberto: título, curva + keyframe, restaurar e parâmetros com régua.
- **Mesclagem**: opacidade com keyframe, curva e restaurar; grade de modos por categoria.
- **Velocidade**: folha com Linear, Curva e Remapear tempo.
- **Volume** e **Suavizar**: folha de 144 dp com deslizantes.
- **Curva**: gráfico por cima da prévia; embaixo copiar, colar, inverter, categorias e lista.
  Em Elástico, Quique e Onda a quantidade é contínua (`ease_count`): a alça desliza sem degraus.
- **Forma, Recorte, Preset, Partículas**: painéis do AUREA dentro da moldura da Edição.
- Com painel aberto, em cima dele fica a faixa única da camada (78 dp) com os keyframes.

## Aparência das camadas
Bloco cheio e arredondado (8) com ícone e nome em itálico; vídeo e foto mostram só as miniaturas. Cor
por tipo em `studioLook`. Sem camada de som, a última linha é "Adicionar música". As faixas de som
ficam sempre depois das visuais, e uma camada só anda entre faixas do tipo dela. Keyframes de tempo
gerados pelo motor ao aparar um clipe com curva de velocidade não são desenhados (`StudioKeys`).
Dividir (`LayerSplit` com `uiMode == 2`) deixa os dois pedaços na mesma faixa e com o mesmo nome.

## Gestos das faixas
Arrastar no vazio: rola o tempo. Pinça: zoom. Toque: escolhe. Arrastar as pontas da camada
escolhida: apara. Segurar a camada: move no tempo e entre faixas (várias camadas por faixa; sem
sobrepor). Segurar a alça: reordena a faixa. Segurar keyframe: move. Segurar marcador: cor.
Seleção múltipla: toque marca; "Agrupar" embaixo.

## Editar texto e animações prontas
Painel com as abas Fonte, Estilo, Tipografia, Animação e o botão do teclado. "Editar" abre o teclado
por cima do painel; fechar o teclado cai nas abas.

Na aba Animação ficam os cartões das animações da camada (Progresso, Baseado em, Aleatório e os
ajustes de cada uma) e a galeria com miniaturas ao vivo: tocar aplica, tocar em outra troca, ✓ mantém,
✕ desfaz. Copiar e colar vale para uma ou todas.

Motor: cada animação do catálogo (`text/TextMotion`, 62 em 6 categorias) é UM `TextAnimator` com
`motion`, `motionProgress` e `motionParams[8]`. Trilhas 512 (progresso) e 513 a 520 (ajustes). No
projeto, seção `TextMotion = 21`, que leitores antigos pulam. Ao aplicar, o progresso ganha keyframes
de 0 a 100 % no clipe inteiro: num bloco muito longo a animação fica lenta, e aproximar os keyframes
resolve. Na Composição o mesmo animador aparece com nome e ajustes próprios.

Observado num vídeo de 59 s do app de referência, enviado pelo usuário: abas, cartão, galeria e o
efeito de "baseado em" e "aleatório". Inferido: as fórmulas de movimento, escritas do zero.

## Situação em 07/12/2026
| | Motor | Android | iOS |
|---|---|---|---|
| Implementado | sim | sim | sim |
| Compilado | sim (Windows e Android) | sim | **não** (sem compilador Swift aqui) |
| Testado | testes no PC | emulador 1080×2400 | **não** |

Não verificado no emulador: trocar som, editar forma, Modelos, Sobreposições, Sons,
arrastar keyframe, pinça, segurar marcador, vincular a pai, "trazer/esticar até aqui", Desagrupar e
tela deitada. Nenhum aparelho físico foi usado.
