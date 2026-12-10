# Mapa de paridade de funções: AUREA v1 → v2

**Regra:** nenhuma função da v1 some na v2. Cada linha diz onde a função está hoje e onde vai ficar com `ui_v2` ligada. Vale para Android e iOS.

**Status: plano.** A v2 ainda não existe; este mapa é revisado e marcado ✓ linha a linha na Fase 4, com o teste no app.

**Origem das linhas:** o uiautomator e os gestos observados na v1 (Composição) em 10/12, mais `AUREA_architecture.md`.

**Legenda:**
- **=** fica igual
- **→** muda de lugar ou de gesto
- **+** novo na v2
- **?** a decidir no checkpoint

## Timeline

| Função | v1 hoje | v2 | |
|---|---|---|---|
| Rolar no tempo | Arrastar a régua ou a área vazia, com trava de eixo e sem inércia | Igual, **com fling** | → |
| Zoom | Pinça centrada no playhead | Pinça **ancorada no ponto focal** | → |
| Scrub | Arrastar a régua; preview em rascunho | Igual; nitidez em ≤ 150 ms depois de soltar | = |
| Selecionar camada | Tocar no clipe ou na linha | Igual | = |
| Mover clipe | Segurar 350–400 ms e arrastar; encaixa em keyframes; auto-rolagem | Segurar ~200–250 ms; encaixa também no playhead, nas bordas e nos marcadores; a auto-rolagem não move o playhead | → |
| Aparar | Botões "Trim the start/end at the playhead" no painel | **Arrastar a borda** (área ≥ 44 dp, balão de tempo) **e** os mesmos botões | + |
| Dividir | Botão Split no painel da camada | Barra de ações acima da timeline | → |
| Velocidade / Áudio | Botões no painel da camada | Barra de ações; os editores continuam no painel | → |
| Reordenar camadas | ≡ + segurar ~450 ms, com hápticos | Igual | = |
| Multisseleção | Toque longo no cabeçalho → barra azul (agrupar, grupo de máscara, excluir, vincular, apagar, mais) | Igual; os comandos também na barra de ações | = |
| Mostrar/ocultar camada | Olho no cabeçalho (24,8 dp desenhado) | Igual, com área de toque ≥ 44 dp e clipe oculto esmaecido | → |
| Ir ao keyframe | Tocar no losango salta o playhead e seleciona | Igual; losangos só do parâmetro ativo (os outros apagados) | → |
| Evento anterior/próximo | Botões ‹ › na barra de play (segurar = início/fim) | Igual | = |
| Marcar instante | Botão de marcador na barra de play | Igual, mais duplo toque na régua e marcação durante o play | + |
| Copiar e colar | Botão na barra de play | Igual | = |
| Modos de visualização | Botão "View modes" | Igual | = |
| Desfazer / refazer | Botões na barra de play (1 gesto = 1 passo) | Igual | = |
| Reproduzir | Play; segurar repete ou toca em meia velocidade | Igual | = |
| Modo Edição (Studio) | Timeline própria, gravada no projeto | **?** Fica igual à v1 nesta etapa (a v2 começa pela Composição). Precisa da decisão do dono. | ? |

## Painel da camada e inspetor

| Função | v1 hoje | v2 | |
|---|---|---|---|
| Ferramentas da camada | Grade de botões por tipo (21,7% da tela) | Igual, na altura fixa do painel | = |
| Mover e transformar | Painel de 40%; preview encolhe; abas Move/Rotate/Scale/Skew; trackpad; Fine | Painel de altura fixa (~22–25%); preview não encolhe; mesmas abas; trackpad; fino também ao afastar o dedo | → |
| Botão de keyframe | ◆ fixo no trilho, com estado | Igual; ‹ ◆ › ∿ ↺ em posição fixa | → |
| Auto-Key | Botão no editor de curva | Igual | = |
| Editor de curva | Botão no trilho; prontas + alças + bezier + inverter | Igual, dentro do painel fixo | = |
| Expressão | Botão "=" no trilho → folha | Igual | = |
| Valor numérico | Arrastar o número; tocar abre o diálogo da calculadora | Arrastar igual; tocar abre o teclado **no painel**, sem diálogo, com as mesmas expressões | → |
| Resetar | Toque longo → "Redefinir" ou ⋮ → "Restaurar padrão" | Os dois, mais **duplo toque** (háptico + undo) | + |
| Cor | Abas No fill/Color/Gradient, paleta, hex, conta-gotas, Fine picker, More colors | Igual | = |
| Edição no preview | Arrastar com encaixe no centro, HUD X/Y/Escala/Rotação; pinça | Igual, mais háptico no encaixe e guias nas bordas | + |
| Fechar painel | ← no topo, "Back to the tools", tocar no preview vazio | Os mesmos, mais **deslizar para baixo** | + |
| Barra do topo | Delete, 3D, Motion blur, Parent, More | Igual | = |

## Efeitos

| Função | v1 hoje | v2 | |
|---|---|---|---|
| Abrir efeitos | Botão Effects no painel da camada | Igual | = |
| Catálogo | Tela cheia: Effects/Plugins, My categories, New category, 13 categorias, busca, miniaturas, ⋯ detalhes, cadeado nos pagos | Igual, com **ordem fixa** das categorias e Recentes/Favoritos no topo | → |
| Depois de adicionar | Volta à pilha com o efeito recolhido | Abre **direto nos parâmetros** | → |
| Pilha | Nome, olho, ≡, um expandido por vez, ⋮, lixeira, deslizar para apagar com Desfazer, ligar/desligar todos | Igual | = |
| Animators (texto) | Linha "Animators" no painel de efeitos | Igual | = |
| Parâmetros | Régua por parâmetro, valor + unidade, interruptores, seções + Avançado | Igual, gerado do `ParamSpec`, com duplo toque para resetar e ‹ › entre keyframes | + |
| Plugins | Aba Plugins no catálogo | Igual | = |

## Fora do editor

| Função | v1 hoje | v2 | |
|---|---|---|---|
| Interface nova (teste) | — | Opção nos Ajustes; desligar volta à v1 na hora, sem perder nada | + |
| Volta automática | — | Depois de 2 crashes com `ui_v2`, abre na v1 | + |
| Formato do projeto | `.aurea` versionado | **Sem mudança**: a flag fica no aparelho | = |
| Lista de projetos, exportar, ajustes | Telas atuais | Iguais (fora do escopo da v2) | = |

**Ainda falta conferir na v1, antes de fechar o mapa:**
- reordenar a pilha de efeitos;
- marcar o ritmo durante o play;
- os gestos do modo Edição.
