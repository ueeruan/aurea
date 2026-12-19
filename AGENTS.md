# Android e iOS

## Engenharia reversa

Use sempre o REA para toda engenharia reversa, incluindo análise de aplicativos,
APKs, binários, pacotes e comportamento em execução. Regra solicitada pelo usuário
em 13/10/2026. Leia a skill `reverse-engineer-anything` e use as ferramentas MCP
ou o CLI do REA. Outras ferramentas podem complementar a análise. Quando uma
capacidade necessária estiver indisponível, diagnostique a limitação e registre
o que foi observado, inferido ou não comprovado.

## Paridade de plataformas

Toda mudança funcional ou de interface no AUREA deve ser implementada nas duas
plataformas. Regra solicitada pelo usuário em 29/09/2026.

- Coloque regras de edição no motor C++ compartilhado; as interfaces controlam o motor.
- Atualize Android/Kotlin e iOS/Swift no mesmo trabalho, inclusive textos e acessibilidade.
- Registre separadamente implementação, compilação e validação em aparelho. Um teste
  do motor ou uma auditoria estática não comprova execução nativa das duas interfaces.
- Use referências externas para especificar comportamento. Não incorpore código,
  shaders ou assets extraídos de outro aplicativo no produto.
- Guarde APKs extraídos e resultados brutos de inspeção somente em `build/reference/`.

## Padrão de interface (sempre)

Toda função nova com interface no celular e no tablet nasce no padrão de edição medido no
Alight Motion. Regra solicitada pelo usuário em 19/12/2026. Referência de comportamento e
medidas: `docs/rea/AM_fluxo_edicao_5.0.273.md` (§§ 9 a 14).

- Painel: trilho à esquerda (‹, ◆, curva, ⋯), cartões que recolhem no meio e abas em coluna
  de ícones à direita.
- Parâmetro: uma linha com rótulo, régua de riscos e caixa de valor. O arrasto inteiro é um
  passo de desfazer, e o ◆ do trilho vale para a linha tocada.
- Use os componentes que já existem, `AmParams.kt` e `AmParams.swift` (`AmCard`, `AmToggleRow`,
  `AmColorRow`, `AmChoiceRow`, `AmNavRow`), em vez de criar outro estilo.
- Gestos da prévia e da linha do tempo seguem a mesma referência.
- Cores, ícones e textos são do AUREA; nada é copiado do outro aplicativo.
- O Aurea PC e o modo Edição mantêm a interface própria, salvo pedido do usuário.
