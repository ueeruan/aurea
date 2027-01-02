# Redes do "Limpar som" — CONVERSÃO NOSSA

Rodam na CPU do aparelho, dentro do motor (`src/audio/clean`). Entram embutidas no
binário do Android, do iOS e do PC por `cmake/AureaAudioNets.cmake`.

| Arquivo | Bytes | SHA-256 | Para quê |
| --- | --- | --- | --- |
| ruido-voz.anet | 4.270.720 | 90a1eeaf1059e5bf011602a9f40aa05d21ea4b2e74af6a2ec2acb977f04aad98 | DeepFilterNet3, meia precisão: Remover ruído e Melhorar voz |
| divisao-voz.anet | 9.833.224 | f486245450354069013449502f8bf946e1d47a26b06531399520da02626c87c8 | Spleeter 2stems, só a rede da voz, 8 bits: Separar voz e música |

## Origem

Download autorizado pelo dono do projeto em 01/01/2027.

| Arquivo | SHA-256 |
| --- | --- |
| DeepFilterNet3_onnx.tar.gz | c94d91f70911001c946e0fabb4aa9adc37045f45a03b56008cb0c8244cb63616 |
| 2stems.tar.gz | f3a90b39dd2874269e8b05a48a86745df897b848c61f3958efc80a39152bd692 |

## Receita

    python -I tools/audio_clean_nets.py ruido   <pasta com enc.onnx, erb_dec.onnx e df_dec.onnx> engine/assets/audio/ruido-voz.anet
    python -I tools/audio_clean_nets.py divisao <pasta do 2stems>/model engine/assets/audio/divisao-voz.anet

## Licenças

- **DeepFilterNet3**: MIT ou Apache-2.0, código e pesos (`LICENSE-DeepFilterNet.txt`).
- **Spleeter**: código MIT. **A licença dos pesos não está totalmente confirmada**
  (`NOTICE-Spleeter.txt`). O dono do projeto sabe disso; a decisão de publicar com
  esta rede é dele.

## Tirar o Spleeter

Configurar com `-DAUREA_AUDIO_SPLIT_NET=OFF` ou, de vez, apagar `divisao-voz.anet`,
`LICENSE-Spleeter.txt` e `NOTICE-Spleeter.txt` (sem o arquivo de pesos o CMake
desliga a opção sozinho). "Separar voz e música" continua, com a conta própria de
`src/audio/clean/CleanSplit.cpp`. Projetos prontos não mudam: a voz e o instrumental
já são arquivos de som deles.
