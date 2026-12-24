# Aurea Live2D — redes de rosto (MediaPipe) — CONVERSÃO NOSSA

Usadas pelo Aurea Live2D no Android, no iOS e no PC: achar o rosto numa foto ou
desenho, separar cabelo/pele/roupa e ler o movimento do rosto de um vídeo. Rodam
na CPU do aparelho (nada sai dele), dentro do motor (`src/ai/TinyNet.cpp`);
entram embutidas no binário por `cmake/AureaHyperNeural.cmake`.

## Origem

Google MediaPipe, licença **Apache-2.0** (`LICENSE-MediaPipe-Face.txt`, aviso em
`NOTICE-MediaPipe-Face.txt`). Download autorizado pelo dono do projeto em 16/12/2026.
Os três primeiros vêm dentro de `face_landmarker.task`.

| Arquivo | Bytes | SHA-256 |
| --- | --- | --- |
| face_detector.tflite | 229.746 | b4578f35940bf5a1a655214a1cce5cab13eba73c1297cd78e1a04c2380b0152f |
| face_landmarks_detector.tflite | 2.553.590 | c7d54204ce0448474c7f3fa9af494787c0965cbdd6f20fc72867e43046bd43d5 |
| face_blendshapes.tflite | 955.312 | 4f36dded049db18d76048567439b2a7f58f1daabc00d78bfe8f3ad396a2d2082 |
| selfie_multiclass_256x256.tflite | 16.371.837 | c6748b1253a99067ef71f7e26ca71096cd449baefa8f101900ea23016507e0e0 |

## Receita

    python -I tools/character/pack_nets.py <pasta do face_landmarker extraído> <selfie_multiclass.tflite> engine/assets/character

| Saída | Bytes | SHA-256 |
| --- | --- | --- |
| face-blendshapes.tnet | 914.616 | 3f3135b51b6b6f6337315a9bc1bc4e82dde471fe820be83acda21d4a7e21d995 |
| face-detector.tnet | 213.296 | f387d7fcb33edfdb01ed8d672fc289ddc0c95a520d31179f74fd72f2acfc039d |
| face-landmarks.tnet | 2.426.004 | 84aaeb91dd8b383bba622b4ba7ef106e493d922cbaa02ead577bc345adbe9e0c |
| person-parts.tnet | 8.161.884 | 4509ff3c97ef390f5577f68761eb7eb19f433844cae1bc78ba232044f643ab2f |

## Rosto de desenho e juntas do corpo

| Arquivo | Bytes | SHA-256 | Origem |
| --- | --- | --- | --- |
| anime-face.casc | 36.668 | dbe4aa8ce94b9c693bdc6da999420907176b68ee25f024ed053091c3b7f1be49 | nagadomi/lbpcascade_animeface (MIT) |
| anime-landmarks.tnet | 19.319.112 | 0c15c1f247f1ce515c050ffe82b934783b22d79054aa3ee5c212776d3335477a | hysts/anime-face-detector-hrnetv2 (MIT) |
| body-joints.param | 12.320 | 6ac84f1c20562df2448cc4436312d5e820834421f1a5758e86153039068d519c | RTMPose-t Human-Art, MMPose (Apache-2.0) |
| body-joints.bin | 6.677.192 | ea52d13f401f78bbec525af316a2d3b0574020a8b39658b73378d9ab7051a460 | idem |
| inpaint.param | 33.804 | 71af1f59e02497eb5dc747eae88ae533715f8fd7d75206ab317df324944df0ae | MI-GAN (Picsart AI Research, MIT): gerador extraído, ncnn fp16 |
| inpaint.bin | 17.564.280 | f451aa2db922132cb86b1f914c2cfcad4dc87f71f8ee1ff8d0f6fa26ebab7b1f | idem |
| anime-parts.param | 9.570 | 566f6bed6f296a33ca43845bbd19249eec09e8203ef8c9e6c6019253532a257c | AureaParts, rede do Aurea treinada do zero (`tools/character/anime_parts`), ncnn fp16 |
| anime-parts.bin | 6.852.444 | 256668523ba6283bb51cb1ecb6c26ab3b9ee17e43f4908640f86046743c302aa | idem |

**Pendente antes de publicar na loja:** os pesos da RTMPose são Apache-2.0, mas o
conjunto de treino Human-Art é descrito pelos autores como de uso não comercial. A
decisão de publicar com este modelo é do dono do projeto. Os dados de treino da
rede de 28 pontos não são informados pelo autor. A MI-GAN (preenchimento do cenário
e do que fica atrás das partes; download autorizado pelo dono em 17/12/2026) tem
pesos MIT, mas foi treinada no Places2, descrito para pesquisa não comercial: a
mesma decisão vale para ela. Licença em `LICENSE-MI-GAN.txt`, o que mudamos em
`NOTICE-MI-GAN.txt`.

## No motor

`ai/Inpaint` (MI-GAN: cenário atrás do personagem e o que fica atrás do cabelo e do tronco),
`character/FaceTrack` (detector, pontos, expressões), `character/CharacterTrace`
(partes do desenho), `character/BodyPose` e `effects/FaceRigLimbs` (braços e
pernas), `character/AutoRig` (medidas → controles) e
`engine/EngineCharacter.cpp` (a API das interfaces).
Testes: `aurea_tests Character` e `aurea_tests FaceRig`.
