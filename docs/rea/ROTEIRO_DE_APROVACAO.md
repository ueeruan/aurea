# Roteiro de aprovação — UI v2 (teste)

São cerca de 10 minutos, no AUREA Beta do celular. A v1 continua instalada ao lado e não muda.

1. **Ligar:** em Ajustes, veja se "Interface nova (teste)" está ligada. No beta, ela já vem ligada.
2. **Aparar pela borda:** crie um projeto com uma forma e escolha o clipe. Arraste a ponta esquerda ou a direita, sem segurar antes. O clipe deve encurtar, a barra de informação deve mostrar o tempo e a duração, e o outro lado não deve se mexer.
3. **Inércia:** deslize rápido na timeline e solte. O tempo continua andando e para logo (cerca de meio segundo). Um toque durante o movimento só para, sem escolher nada.
4. **Pinça:** ponha dois dedos sobre um instante, longe do meio, e abra os dedos. O instante sob os dedos deve ficar sob os dedos.
5. **Pegar o clipe:** segure o clipe na visão geral. Ele deve levantar em cerca de 0,2 s, antes era 0,4 s.
6. **Encaixe:** arraste um clipe perto do playhead. Ele deve grudar no playhead, com um pequeno tranco.
7. **Painel:** abra Cor, Efeitos ou outro painel. O preview **não** deve encolher, e a linha da camada deve continuar à vista em cima do painel.
8. **Deslizar para fechar:** arraste o painel para baixo pelo cabeçalho. Ele deve fechar. Rolar a lista e mexer nos sliders continua funcionando.
9. **Efeito novo:** em Efeitos, adicione um efeito. Ele já deve abrir com os parâmetros. Volte ao catálogo e veja se as categorias estão no mesmo lugar da primeira vez.
10. **Toque duplo:** mude um parâmetro de número e toque duas vezes no nome dele. Ele volta ao padrão com uma vibração, e Desfazer devolve o valor anterior.
11. **Limite:** arraste uma régua (opacidade, por exemplo) até o 0 ou o máximo. Deve vibrar uma vez ao encostar.
12. **‹ › nos efeitos:** anime um parâmetro de efeito com 2 keyframes e abra o efeito. No ⋯ do trilho, "Keyframe anterior" e "Próximo keyframe" devem levar o cabeçote até eles.
13. **Teclado:** toque no número de um parâmetro. O teclado abre no lugar do painel, e a timeline continua à vista.
14. **Desligar:** desligue a opção nos Ajustes e abra um projeto. Tudo deve estar como na v1.

Se algo travar o app duas vezes seguidas, ele volta sozinho para a v1 e avisa nos Ajustes.
