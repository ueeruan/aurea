# =============================================================================
#  AUREA ENGINE — núcleo C++23 compartilhado entre Android e iOS.
#
#     CPU organiza. GPU processa. Hardware decodifica. Hardware codifica.
#     UI apenas controla.
#
#  Alvos:
#    aurea_core    tudo que independe de API gráfica e de SO: timeline,
#                  playback, FrameGraph, EffectGraph, efeitos, renderer (sobre
#                  GPUBackend), SPIR-V embutido. Roda nos testes do host.
#    aurea_vulkan  o backend Vulkan. O MESMO código no Android e no host de
#                  testes (sem superfície), para os testes visuais usarem os
#                  shaders reais.
#    aurea         a .so do Android: JNI + MediaCodec + render thread.
# =============================================================================
cmake_minimum_required(VERSION 3.22)

project(AureaEngine
        VERSION 2.0.0
        DESCRIPTION "Aurea Editor — motor de composicao e render"
        LANGUAGES C CXX)   # C: ufbx.c

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "" FORCE)
endif()

if(ANDROID)
    set(AUREA_PLATFORM_ANDROID ON)
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(AUREA_PLATFORM_IOS ON)
else()
    set(AUREA_PLATFORM_HOST ON)
endif()

option(AUREA_BUILD_TESTS      "Compila os testes do motor"      ON)
option(AUREA_ENABLE_SANITIZE  "ASan/UBSan no host"              OFF)

# ASan no host Windows (§136): o MSVC tem AddressSanitizer (não tem UBSan).
# Vale para TODOS os alvos (núcleo, Vulkan, terceiros e testes) — um alvo sem
# instrumentação no meio esconde a escrita fora do buffer que ele fizer.
# Build separado: engine/build/asan. Para rodar, a DLL do ASan
# (clang_rt.asan_dynamic-x86_64.dll, pasta bin do MSVC) precisa estar no PATH.
if(AUREA_ENABLE_SANITIZE AND MSVC)
    # /bigobj: com a instrumentação o harfbuzz.cc passa do limite de seções do .obj.
    add_compile_options(/fsanitize=address /Zi /bigobj)
    add_link_options(/INCREMENTAL:NO /DEBUG)
endif()

include(cmake/AureaShaders.cmake)

# -----------------------------------------------------------------------------
# Shaders: GLSL → SPIR-V → .cpp embutido (ver cmake/AureaShaders.cmake).
# -----------------------------------------------------------------------------
aurea_compile_shaders(AUREA_SHADER_SOURCES AUREA_GENERATED_INCLUDE)

# -----------------------------------------------------------------------------
# aurea_core
# -----------------------------------------------------------------------------
set(AUREA_CORE_SOURCES
    src/core/Log.cpp
    src/core/Time.cpp
    src/core/MiniXml.cpp
    src/core/Thread.cpp
    src/core/SafeAlloc.cpp
    src/ui/BuiltinPropertySchema.cpp
    src/memory/MemoryManager.cpp
    src/jobs/JobSystem.cpp
    src/command/History.cpp
    src/platform/DeviceCapabilities.cpp
    src/animation/Curve.cpp
    src/animation/Track.cpp
    src/animation/KeyframeOptimize.cpp
    src/animation/KeyframeAssist.cpp      # lote K: inverter, escala exponencial, suavizador
    src/animation/MotionSculpt.cpp        # 1.1.1: gesto -> trajetoria -> keyframes
    src/timeline/Composition.cpp
    src/timeline/LayerAnimator.cpp
    src/timeline/Timeline.cpp
    src/timeline/Rig.cpp
    src/timeline/ShapeGeometry.cpp
    src/timeline/LayerWorld.cpp   # AE animation: matrizes da camada + Auto-Orientar + câmera de dois nós
    src/timeline/CameraMotion.cpp
    src/timeline/PathRig.cpp      # lote M: RotoBezier, Points Follow Nulls, Nulls Follow Points, Trace Path
    src/project/Project.cpp
    src/project/Serialization.cpp
    src/project/FileIO.cpp
    src/project/Presets.cpp
    src/project/EffectCategories.cpp
    src/project/AlightMotion.cpp
    src/project/AeImportFfx.cpp
    src/project/AeProject.cpp
    src/project/AeProjectSource.cpp
    src/project/AeImportBind.cpp
    src/project/AeImportTable.cpp
    src/project/AeImportApply.cpp
    src/project/AeScript.cpp
    src/project/AeScriptDom.cpp
    src/engine/EngineAeImport.cpp
    src/project/Psd.cpp
    src/engine/EnginePsd.cpp
    src/engine/EngineGrid.cpp
    src/timeline/GridLayout.cpp
    src/effects/builtin/GridLayoutEffect.cpp
    src/effects/builtin/AuroraEffect.cpp
    src/effects/builtin/ReflectiveFloorEffect.cpp
    src/effects/builtin/ColorGradeEffect.cpp
    src/engine/EngineColor.cpp
    src/effects/builtin/ConstellationEffect.cpp
    src/effects/builtin/EnhanceEffect.cpp
    src/effects/builtin/CopyBackgroundEffect.cpp
    src/effects/builtin/WaterWrapBallpointEffects.cpp
    src/project/ProjectPackage.cpp
    src/project/MediaStorage.cpp   # 0.5.2 armazenamento: o que pode sair do disco
    src/project/ProjectTrash.cpp   # 1.2.5 lixeira de projetos (30 dias)
    src/export/ImageEncode.cpp
    src/export/WebpEncode.cpp      # 1.2.5 WebP sem perda (animado), sem biblioteca de fora
    src/export/ExportRecovery.cpp
    src/export/ExportPacketLog.cpp
    src/export/ExportCheckpoint.cpp
    src/export/ExportSinkStartup.cpp
    src/export/OfflineFrameQueue.cpp
    src/export/OfflineFrameRenderer.cpp
    src/export/PortableVideoSource.cpp
    src/export/OfflineAudioSnapshot.cpp
    src/export/OfflineAudioBlockSource.cpp
    src/export/FFmpegExportSink.cpp
    src/export/AndroidVideoEncoder.cpp
    src/export/AppleVideoEncoder.cpp   # iOS: VTCompressionSession sem copia (18/11/2026)
    src/render/GPUCapabilities.cpp
    src/render/FrameGraph.cpp
    src/render/ShaderLibrary.cpp
    src/render/TemporalReconstruction.cpp
    src/render/RuntimeShaders.cpp
    src/render/RenderScheduler.cpp
    src/render/Renderer.cpp
    src/render/CutTransition.cpp
    src/render/CutTransitionOptical.cpp
    src/render/PreRenderCache.cpp
    src/render/PreRenderPlan.cpp    # 1.0.2 Pre Render & Pre Export: qualidade, cabe ~Xs, livro por trecho
    src/render/MaskRaster.cpp
    src/render/ParticleExtras.cpp
    src/render/ParticleScene.cpp
    src/render/RendererDepth.cpp
    src/render/RendererEffectSequence.cpp
    src/render/EffectThumbnails.cpp
    src/render/EffectThumbnailArt.cpp
    src/render/RendererRoto.cpp
    src/render/RendererBgRemove.cpp
    src/render/RendererAudio.cpp
    src/effects/Parameter.cpp
    src/effects/CubeLut.cpp
    src/effects/HeadbopMotion.cpp
    src/effects/Palette.cpp
    src/effects/EffectGraph.cpp
    src/effects/builtin/ColorEffects.cpp
    src/effects/builtin/BlurEffects.cpp
    src/effects/builtin/GlowEffect.cpp
    src/effects/builtin/TransformEffect.cpp
    src/effects/builtin/MotionTileEffect.cpp
    src/effects/builtin/TrackerEffects.cpp
    src/effects/builtin/MotionDetectEffect.cpp
    src/effects/builtin/RetroDisplaceEffects.cpp
    src/effects/builtin/DatamoshEffect.cpp
    src/effects/builtin/AureaMoshEffect.cpp
    src/effects/builtin/PixelGalaticEffect.cpp
    src/effects/builtin/KeyingEffects.cpp
    src/effects/builtin/ExpressionControls.cpp
    src/effects/builtin/EchoEffect.cpp
    src/effects/builtin/EffectsSupport.cpp
    src/effects/builtin/DistortEffects.cpp
    src/effects/builtin/GapEffects046.cpp
    src/effects/builtin/SeaEffects.cpp   # 0.5.2 pacote "Mar": oceano, embaixo d'água, cáusticas, onda na praia
    src/effects/builtin/TextureOverlayEffect.cpp   # 0.5.2 Textura (sobreposição procedural)
    src/effects/builtin/AeEffects2026Color.cpp
    src/effects/builtin/AeEffects2026Stylize.cpp
    src/effects/builtin/AeEffects2026Generate.cpp
    src/effects/builtin/AeEffects2026Extra.cpp
    src/effects/builtin/AeToneEffects.cpp        # 1.2.6: níveis/contraste/cor automáticos, equalizar, sombras e realces…
    src/effects/builtin/AePaintEffects.cpp       # 1.2.6: ondas, contornos luminosos, rabisco, escrever, traço, fluxo
    src/effects/builtin/AudioVoiceEffects.cpp    # 1.2.6: mudador de voz e nivelar volume
    src/effects/builtin/SurfaceDeformEffects.cpp
    src/effects/builtin/BendEffect.cpp
    src/effects/builtin/PageTurnEffect.cpp
    src/effects/builtin/OpticalStylizeEffects.cpp
    src/effects/builtin/LiquidGlassEffect.cpp
    src/effects/builtin/StylizeEffects.cpp
    src/effects/builtin/LightEffects.cpp
    src/effects/builtin/DeepGlowReference.cpp
    src/effects/builtin/GlitchEffects.cpp
    src/effects/builtin/TwitchReferenceEffect.cpp
    src/effects/builtin/CartoonMotionEffect.cpp
    src/effects/builtin/FastBlurReference.cpp
    src/effects/builtin/TemporalEffects.cpp
    src/effects/builtin/TransitionEffects.cpp
    src/effects/builtin/RadialWipeReferenceEffect.cpp
    src/effects/builtin/RadialBlurReferenceEffect.cpp
    src/effects/builtin/RadialShadowReferenceEffect.cpp
    src/effects/builtin/ReferenceBatchA.cpp
    src/effects/builtin/UpscaleReferenceEffect.cpp
    src/effects/builtin/ProceduralWipeEffects.cpp
    src/effects/builtin/LensGradientEffect.cpp
    src/effects/builtin/PixelEncoderEffect.cpp
    src/effects/builtin/StarglowEffect.cpp
    src/effects/builtin/PixDitherEffect.cpp
    src/effects/builtin/ColorQuantizeEffects.cpp
    src/effects/builtin/GlowScanEffect.cpp
    src/effects/builtin/VideoGlitchEffect.cpp
    src/effects/builtin/DisplaceTransformEffect.cpp
    src/effects/builtin/OpticalEffects.cpp
    src/effects/builtin/CornerPinEffect.cpp
    src/effects/builtin/MediaLabEffects.cpp
    src/effects/builtin/StudioLightEffects.cpp
    src/effects/builtin/TraceryEffect.cpp
    src/effects/builtin/PatternEffects.cpp
    src/effects/builtin/SampledBlurEffects.cpp
    src/effects/builtin/MotionBehaviorEffects.cpp
    src/effects/builtin/MotionExtras.cpp
    src/effects/builtin/RepeatExtras.cpp
    src/effects/builtin/Scene3DToolEffects.cpp   # deformar, espalhar, física, movimento de câmera
    src/effects/builtin/MeshWarpEffect.cpp
    src/effects/Puppet.cpp
    src/effects/builtin/PuppetEffect.cpp
    src/effects/Deformers.cpp                    # 1.2.0 F9: deformadores estilo Live2D
    src/effects/builtin/DeformersEffect.cpp
    src/effects/FaceRig.cpp                      # Rig 2D de rosto
    src/effects/builtin/FaceRigEffect.cpp
    src/effects/FaceRigParts.cpp                 # Rig 2D v2: separar em partes
    src/effects/FaceRigPartEdit.cpp              # Aurea Live2D: corrigir partes com pincel
    src/effects/FaceRigLimbs.cpp                 # corpo inteiro: braços e pernas com ossos
    src/effects/builtin/FaceRigPartEffect.cpp
    src/ai/TinyNet.cpp                           # Aurea Live2D: redes pequenas na CPU
    src/character/FaceTrack.cpp                  # rosto, expressões e partes da pessoa
    src/character/CharacterTrace.cpp             # autotrace: personagem -> partes
    src/character/AnimeParts.cpp                 # o que a rede de desenhos viu (AureaParts)
    src/character/AnimeFace.cpp                  # rosto de desenho (28 pontos)
    src/character/CharacterScan.cpp
    src/character/BodyPose.cpp
    src/character/AutoRig.cpp                    # movimento de um video -> keyframes
    src/effects/HeadbopRig.cpp
    src/effects/builtin/HeadbopEffect.cpp
    src/effects/builtin/KeyingExtras.cpp
    src/effects/builtin/FinishingEffects.cpp
    src/effects/builtin/GenerateEffects.cpp
    src/effects/builtin/MatteEffects.cpp
    src/effects/builtin/RasterExtrudeEffect.cpp
    src/effects/builtin/DepthReliefEffect.cpp
    src/effects/builtin/VolumetricLightEffect.cpp
    src/effects/builtin/DepthLightEffect.cpp
    src/effects/builtin/ExtrudeReferenceEffect.cpp
    src/effects/builtin/ExtrudeReferencePaths.cpp
    src/effects/builtin/ExtrudeReferenceGeometry.cpp
    src/effects/builtin/ReferenceBatchC.cpp
    src/effects/builtin/Fx115.cpp
    src/effects/builtin/FxAdjust.cpp
    src/effects/builtin/FxBlur.cpp
    src/effects/builtin/FxBlur2.cpp
    src/effects/builtin/FxDistort.cpp
    src/effects/builtin/FxStylize.cpp
    src/effects/builtin/FxWipe.cpp
    src/effects/builtin/FxDissolve.cpp
    src/effects/builtin/FxRender.cpp
    src/effects/builtin/FxMotionTransition.cpp
    src/effects/builtin/FxStylize3.cpp
    src/effects/builtin/FxStylize4.cpp
    src/effects/builtin/FxComposite.cpp
    src/effects/builtin/FxTime.cpp
    src/effects/builtin/FxLight.cpp
    src/effects/builtin/FxStrip.cpp
    src/effects/builtin/FxClouds.cpp
    src/effects/builtin/FxTexture.cpp
    src/effects/builtin/SmearReference.cpp
    src/effects/builtin/GlitchifyReference.cpp
    src/effects/builtin/CardReferenceEffects.cpp
    src/effects/builtin/ReferenceBatchB.cpp
    src/effects/builtin/VhsLookEffect.cpp
    src/effects/builtin/DepthEffects.cpp
    src/effects/builtin/RotobrushEffect.cpp
    src/effects/builtin/BackgroundRemoveEffect.cpp
    src/effects/builtin/LensDistortionEffect.cpp
    src/effects/builtin/AudioPackEffects.cpp
    src/effects/builtin/ParticularEffect.cpp
    src/effects/builtin/DisintegrateEffect.cpp
    src/effects/builtin/Object3DEffects.cpp
    src/effects/builtin/Explode3DEffect.cpp
    src/effects/builtin/FlowTimeEffects.cpp
    src/effects/builtin/FlowTimeMigrate.cpp
    src/effects/builtin/CCEffects.cpp
    src/effects/builtin/CCStylizeEffects.cpp
    src/effects/builtin/CCTransitions.cpp
    src/effects/builtin/SaberEffect.cpp
    src/effects/builtin/LumaDissolveEffect.cpp
    src/effects/builtin/DrawingProgressEffect.cpp
    src/effects/builtin/TileShiftEffects.cpp        # 0.4.5: Tile Shift, Hexagon Tile Rotate/Shift
    src/effects/builtin/HollowBoxEffect.cpp         # 0.4.5: Hollow Box
    src/effects/builtin/TimeDisplacementEffect.cpp  # 0.4.5: Time Displacement
    src/expr/Expression.cpp
    src/plugins/PluginExpr.cpp
    src/plugins/AudioGraph.cpp
    src/plugins/AudioDsp.cpp
    src/plugins/PluginManifest.cpp
    src/plugins/PluginIsf.cpp
    src/plugins/PluginShader.cpp
    src/plugins/PluginEffects.cpp
    src/plugins/PluginManager.cpp
    src/plugins/PluginCreator.cpp       # 1.2.5: criar plugin dentro do app
    src/plugins/PluginSimulation.cpp
    # 0.3.4 plugins: interface, scripts (AureaScript) e APIs
    src/plugins/PluginUiManifest.cpp
    src/plugins/PluginRuntime.cpp
    src/plugins/script/ScriptParser.cpp
    src/plugins/script/ScriptInterp.cpp
    src/plugins/script/ScriptBuiltins.cpp
    src/media/DecodedFrameCache.cpp
    src/media/YuvLayout.cpp
    src/media/P010Upload.cpp
    src/media/VideoSource.cpp
    src/media/MediaManager.cpp
    src/media/ImageSequence.cpp
    src/media/SourceWindow.cpp
    src/media/MediaCut.cpp
    src/media/MediaRelink.cpp   # 1.0.8: mídia ausente religada antes do erro 18
    src/media/ThumbnailService.cpp
    src/media/PreviewProxy.cpp
    src/media/ImageCache.cpp   # fotos residentes com despejo LRU
    src/ai/DepthMapService.cpp
    src/ai/RotoMatte.cpp
    src/ai/RotoService.cpp
    src/ai/BackgroundRemoval.cpp
    src/ai/RotoRefine.cpp
    src/audio/AudioCore.cpp
    src/audio/Fft.cpp
    src/audio/PartitionedConvolution.cpp
    src/audio/AudioBlockCache.cpp
    src/audio/AudioMixer.cpp
    src/audio/AudioFx.cpp
    src/audio/AudioEngine.cpp
    src/audio/Waveform.cpp
    src/audio/MusicEnvelope.cpp         # 01/2027 modelos do editor: a altura do som por instante
    src/audio/Beats.cpp
    src/audio/Spectrum.cpp
    # Limpeza de som: ruído, voz e separar voz da música (audio/AudioClean.hpp).
    src/audio/clean/CleanStft.cpp
    src/audio/clean/CleanNoise.cpp
    src/audio/clean/CleanVoice.cpp
    src/audio/clean/CleanSplit.cpp
    src/audio/clean/CleanPipeline.cpp
    src/audio/clean/CleanNet.cpp
    src/audio/clean/CleanSpeech.cpp
    src/audio/clean/CleanVoiceNet.cpp
    src/audio/clean/CleanSplitNet.cpp
    src/tracking/PointTracker.cpp
    src/tracking/CameraTracker.cpp
    src/tracking/MotionGeometry.cpp
    src/text/Text.cpp
    src/text/FontManager.cpp
    src/text/FontUnpack.cpp
    src/text/TextAnimator.cpp
    src/text/TextAnimatorPro.cpp
    src/text/TextMotion.cpp
    src/text/TextTransform.cpp
    src/text/TextGradient.cpp
    src/text/TextAnimatorMigrate.cpp
    src/text/Captions.cpp
    src/text/CaptionMotion.cpp
    src/engine/EngineCaptions.cpp
    src/engine/EngineTextExplode.cpp
    src/engine/EngineUiMode.cpp
    src/engine/EngineCut.cpp
    src/engine/EngineCaptionPresets.cpp
    src/autoedit/AutoEditAudio.cpp     # 1.0.8 Edição automática (regras puras)
    src/autoedit/AutoEditCuts.cpp
    src/autoedit/AutoEditMotion.cpp
    src/autoedit/AutoEditSounds.cpp
    src/autoedit/AutoEditStyle.cpp     # 1.1.4 Estilo 1 (legenda cinética)
    src/autoedit/LyricEdit.cpp         # 1.2.0 Biblioteca de edits (edit de letra)
    src/engine/EngineAutoEdit.cpp
    src/engine/EngineLyricEdit.cpp      # 1.2.0 Biblioteca de edits
    src/project/Mockups.cpp             # 01/2027 modelos do editor (assets/mockups/modelos.txt)
    src/engine/EngineMockups.cpp
    src/engine/EngineAssistant.cpp
    src/engine/EngineMcpTools.cpp
    src/engine/EnginePluginTools.cpp
    src/vector/Vector.cpp
    src/vector/ContourTrace.cpp
    src/vector/Clipper.cpp
    src/vector/Svg.cpp
    src/vector/VectorDocument.cpp
    src/vector/PathEdit.cpp
    src/vector/VectorModifiers.cpp
    src/engine/EngineVector.cpp
    src/engine/EngineVector3D.cpp   # pontos do vetor 3D no palco
    src/engine/EngineRig.cpp
    src/engine/EngineMeshWarp.cpp
    src/engine/EnginePuppet.cpp
    src/engine/EngineDeformers.cpp   # 1.2.0 F9: deformadores no palco
    src/engine/EngineFaceRig.cpp   # Rig 2D de rosto
    src/engine/EngineFaceRigParts.cpp   # Rig 2D v2: separar em partes
    src/engine/EngineCharacter.cpp   # Aurea Live2D: estudio de personagem
    src/engine/EngineHeadbop.cpp   # 0.5.2 Headbop
    src/engine/EngineShape3D.cpp
    src/engine/EngineTerrain.cpp
    src/engine/EngineRigPose.cpp
    src/engine/EngineRigSkeleton.cpp
    src/engine/EngineMocap.cpp   # 0.3.6 Motion Capture (BETA)
    src/rig/Mocap.cpp            # 0.3.6 Motion Capture (BETA): solver
    src/engine/EngineAutoRig.cpp # 0.3.6 AutoRig 3D (BETA)
    src/rig/Humanoid.cpp         # 0.3.6 esqueleto humanoide canonico
    src/rig/AutoRig.cpp          # 0.3.6 AutoRig 3D: deteccao + pesos
    src/rig/Ik.cpp               # 0.3.6 IK de dois ossos
    src/engine/EngineMedia.cpp
    src/engine/EngineOmegaTimeline.cpp
    src/engine/EngineGroupInline.cpp
    src/engine/EngineOmegaLayer.cpp
    src/engine/EngineOmegaEffects.cpp
    src/engine/EngineOmegaContent.cpp
    src/engine/EngineOmegaAdd.cpp
    src/engine/EngineOmegaAppearance.cpp
    src/engine/EngineOmegaChrome.cpp
    src/engine/EngineOmegaOutline.cpp   # bugs 0.3.4: converter em contorno
    src/engine/EngineAeCompositing.cpp  # AE compositing: tímidas, preservar transparência, queda do feather
    src/engine/EngineAeTimeline.cpp     # timeline do AE: marcas de camada, área de trabalho, escalar/easy ease, alinhar
    src/engine/EngineAeKeys.cpp         # lote K: assistentes de keyframe do AE, bézier automática/contínua, vagante, Motion Sketch
    src/engine/EngineAeAnimation.cpp    # AE animation: texto-fonte, auto-orientar, câmera de dois nós
    src/engine/EngineMotionSculpt.cpp   # 1.1.1: Motion Sculpt (gesto vira keys de posicao)
    src/engine/EngineAeLayers.cpp       # AE layers: qualidade, clipe do modelo 3D, guias da prévia
    src/engine/EngineModelPanel.cpp     # painel do modelo 3D: visuais do material, Evolução/Repetir/Velocidade do clipe
    src/engine/EngineAudioClean.cpp     # remover ruído, melhorar voz e separar voz da música
    src/engine/EngineAudioTools.cpp     # som em WAV e abaixar a música com a voz
    src/engine/EngineAeAssist.cpp       # lote X: Convert Audio to Keyframes
    src/engine/EngineAeTextOutline.cpp  # lote X: Create Shapes / Masks from Text
    src/engine/EngineVectorTree.cpp     # lote X: árvore de formas do AE (listar e editar pela ponte)
    src/vector/VectorTree.cpp           # lote X: grupo vetorial em ordem livre, itens a mais, grupos de dentro
    src/vector/VectorTreeDocument.cpp   # lote X: o fluxo da árvore (seção VectorTree do projeto)
    src/engine/EngineAeMasks.cpp        # lote M: nulos de caminhos, auto-trace, feather variável, RotoBezier, travar/ocultar máscara
    src/engine/EnginePluginsV2.cpp   # 0.3.4 plugins
    src/engine/EnginePluginCreator.cpp   # 1.2.5: criar plugin dentro do app
    src/engine/EngineImageSequence.cpp
    src/engine/EngineStorage.cpp   # 0.5.2 armazenamento (apagar projeto, tela, PreRender)
    src/engine/EnginePreRenderRange.cpp   # 1.0.2 Pre Render & Pre Export (trecho, qualidade, pre-export)
    src/engine/EngineProxy.cpp
    src/engine/EngineLayerAnim.cpp
    src/engine/EngineRoto.cpp
    src/engine/EngineAreaDeepLight.cpp
    src/engine/EngineDepthScene.cpp
    src/engine/EngineBgRemove.cpp
    src/engine/EngineImageEnhance.cpp
    src/playback/Playback.cpp
    src/scene3d/GltfImporter.cpp
    src/scene3d/ModelBudget.cpp
    src/scene3d/SceneRenderer.cpp
    src/scene3d/GroundPlacement.cpp
    src/scene3d/Environment.cpp
    src/scene3d/EnvironmentJob.cpp
    src/scene3d/HdriImage.cpp
    src/scene3d/StudioEnvironment.cpp
    src/scene3d/SceneMood.cpp
    src/engine/EngineSceneMood.cpp
    src/scene3d/Animation.cpp
    src/scene3d/Text3D.cpp
    src/scene3d/Shape3D.cpp
    src/scene3d/Cloud3D.cpp
    src/scene3d/Terrain.cpp
    src/scene3d/PartEffects.cpp
    src/scene3d/Explode3D.cpp
    src/scene3d/Deform3D.cpp
    src/scene3d/Physics3D.cpp
    src/scene3d/Copies3D.cpp
    src/scene3d/ForceField3D.cpp
    src/scene3d/RigPose.cpp
    src/scene3d/RigSkeleton.cpp
    src/scene3d/MaterialPreview.cpp
    src/scene3d/PbrTextureSet.cpp
    src/scene3d/PbrArchive.cpp
    src/engine/Engine.cpp
    src/engine/EngineRealCamera.cpp
    src/tracking/RealCameraCapture.cpp
    src/engine/EngineMotion.cpp
    src/engine/EngineMotion.cpp
    # AureaHyper (0.3.2): grafo, registro das etapas, plano/estimativa,
    # estabilização, detecção de entrelaçado, efeitos de camada e a API.
    src/hyper/Hyper.cpp
    src/hyper/HyperRegistry.cpp
    src/hyper/HyperGraph.cpp
    src/hyper/HyperPlan.cpp
    src/hyper/HyperAnalysis.cpp
    src/hyper/HyperStabilize.cpp
    src/hyper/HyperTurbo.cpp
    src/effects/builtin/HyperEffects.cpp
    src/engine/EngineHyper.cpp
    ${AUREA_SHADER_SOURCES}
)
# As redes do Hyper (outro dono: src/hyper/neural/**). Entram sozinhas; com
# NeuralStages.cpp presente ele define register_neural_stages (senão o padrão
# vazio de HyperRegistry.cpp).
file(GLOB_RECURSE AUREA_HYPER_NEURAL_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/hyper/neural/*.cpp)
list(APPEND AUREA_CORE_SOURCES ${AUREA_HYPER_NEURAL_SOURCES})

# -----------------------------------------------------------------------------
# Terceiros (third_party/README.md). Compilados à parte, com os avisos deles:
# o /W4 do motor não vale para código que não é nosso.
# -----------------------------------------------------------------------------
file(GLOB AUREA_MESHOPT_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/src/*.cpp)
add_library(aurea_thirdparty STATIC ${AUREA_MESHOPT_SOURCES} ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx/ufbx.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/basisu/transcoder/basisu_transcoder.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/basisu/zstd/zstddeclib.c
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/harfbuzz/src/harfbuzz.cc
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinyexr/tinyexr.cc)
# KTX2 (ETC1S e UASTC, com Zstd) transcodificado para RGBA no import; os
# alvos de GPU que o motor não usa ficam fora (binário menor). PUBLIC: o
# cabeçalho do transcoder precisa ver a mesma configuração.
target_compile_definitions(aurea_thirdparty PUBLIC
    BASISD_SUPPORT_KTX2=1 BASISD_SUPPORT_KTX2_ZSTD=1
    BASISD_SUPPORT_PVRTC1=0 BASISD_SUPPORT_PVRTC2=0 BASISD_SUPPORT_ATC=0 BASISD_SUPPORT_FXT1=0
    BASISD_SUPPORT_ETC2_EAC_RG11=0 BASISD_SUPPORT_UASTC_HDR=0)
target_include_directories(aurea_thirdparty PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/ufbx
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/src
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/cgltf
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/tinyexr
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/basisu/transcoder
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/harfbuzz/src)
target_compile_options(aurea_thirdparty PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W0 /utf-8>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w -fno-exceptions>
    $<$<AND:$<CONFIG:Release,RelWithDebInfo>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-O2>)
set_target_properties(aurea_thirdparty PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(aurea_core STATIC ${AUREA_CORE_SOURCES})
set(photographic_studio_hdr "${CMAKE_CURRENT_SOURCE_DIR}/assets/environments/pav_studio_03_1k.hdr")
set(photographic_studio_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/PhotographicStudio.cpp")
add_custom_command(OUTPUT "${photographic_studio_cpp}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${photographic_studio_hdr}" "-DOUTPUT=${photographic_studio_cpp}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedStudioHdr.cmake"
    DEPENDS "${photographic_studio_hdr}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedStudioHdr.cmake"
    VERBATIM)
target_sources(aurea_core PRIVATE "${photographic_studio_cpp}")
# 01/2027: os modelos do editor, de um arquivo só, dentro do motor.
set(mockups_txt "${CMAKE_CURRENT_SOURCE_DIR}/assets/mockups/modelos.txt")
set(mockups_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/MockupsSource.cpp")
add_custom_command(OUTPUT "${mockups_cpp}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${mockups_txt}" "-DOUTPUT=${mockups_cpp}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedMockups.cmake"
    DEPENDS "${mockups_txt}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedMockups.cmake"
    VERBATIM)
target_sources(aurea_core PRIVATE "${mockups_cpp}")
include(cmake/AureaProjectArchives.cmake)
target_link_libraries(aurea_core PRIVATE archive_static)
set_source_files_properties(src/project/AeProjectSource.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${AUREA_ARCHIVE_INCLUDE_DIR}"
    COMPILE_DEFINITIONS LIBARCHIVE_STATIC)
include(cmake/AureaNcnn.cmake)
include(cmake/AureaAudioNets.cmake)
include(cmake/AureaWhisper.cmake)
target_link_libraries(aurea_core PUBLIC aurea_thirdparty)
# Plugins de efeito: o glslang que compila o GLSL deles no aparelho (o do ncnn
# quando ele já está no binário; senão o mesmo, fixado, compilado aqui).
include(cmake/AureaRuntimeShaders.cmake)
if(AUREA_RUNTIME_SHADERS_READY)
    target_link_libraries(aurea_core PRIVATE ${AUREA_RUNTIME_GLSLANG_LINK})
    set_source_files_properties(src/render/RuntimeShaders.cpp PROPERTIES COMPILE_DEFINITIONS AUREA_RUNTIME_SHADERS=1)
endif()
include(cmake/AureaFFmpeg.cmake)
target_link_libraries(aurea_core PUBLIC aurea_ffmpeg)

target_include_directories(aurea_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${AUREA_GENERATED_INCLUDE}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/hyper/neural/NeuralStages.cpp)
    set_source_files_properties(src/hyper/HyperRegistry.cpp src/engine/EngineHyper.cpp PROPERTIES COMPILE_DEFINITIONS AUREA_HYPER_HAS_NEURAL=1)
endif()
target_compile_definitions(aurea_core
    PUBLIC
        AUREA_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
        AUREA_VERSION_MINOR=${PROJECT_VERSION_MINOR}
        AUREA_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
)

if(AUREA_PLATFORM_ANDROID)
    # Keep the GL decoder bridge's color math byte-for-byte identical to the
    # shared shaders. Both aurea and aurea_media_probe inherit this include
    # directory through aurea_core. Regenerate when the source GLSL changes.
    set(_video_color_glsl "${CMAKE_CURRENT_SOURCE_DIR}/shaders/common/color.glsl")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_video_color_glsl}")
    file(READ "${_video_color_glsl}" AUREA_SHARED_COLOR_GLSL)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/VideoColorGlsl.hpp.in"
        "${AUREA_GENERATED_INCLUDE}/aurea/shaders/VideoColorGlsl.hpp" @ONLY)
    target_compile_definitions(aurea_core PUBLIC AUREA_PLATFORM_ANDROID=1)
    # Encoder do aparelho com entrada por Surface (export/AndroidVideoEncoder):
    # contexto EGL próprio que desenha o quadro na Surface do MediaCodec.
    target_link_libraries(aurea_core PUBLIC EGL GLESv3)
elseif(AUREA_PLATFORM_IOS)
    target_compile_definitions(aurea_core PUBLIC AUREA_PLATFORM_IOS=1)
else()
    target_compile_definitions(aurea_core PUBLIC AUREA_PLATFORM_HOST=1)
endif()

# Exceções DESLIGADAS: nenhuma fronteira do motor pode lançar. /utf-8: o fonte
# tem acentos nos comentários, e sem a flag o MSVC lê com a página de código do
# sistema e o erro aparece longe da causa.
set(AUREA_WARNINGS
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /EHsc- /Zc:__cplusplus /utf-8>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic -fno-exceptions>
)
target_compile_options(aurea_core PRIVATE ${AUREA_WARNINGS})
# These import boundaries catch allocation failures and translate them to
# Status. Their allocating dependencies need unwind cleanup too, so a failed
# staging allocation releases local vectors and project snapshots on mobile.
set(AUREA_IMPORT_BOUNDARIES
    src/scene3d/PbrTextureSet.cpp
    # 0.5.3: buffers de foto sem lançar (core/SafeAlloc.hpp).
    src/core/SafeAlloc.cpp
    src/audio/Beats.cpp
    src/audio/AudioBlockCache.cpp
    src/engine/Engine.cpp
    src/engine/EngineMedia.cpp
    src/engine/EngineOmegaTimeline.cpp
    src/engine/EngineGroupInline.cpp
    src/engine/EngineOmegaLayer.cpp
    src/engine/EngineOmegaEffects.cpp
    src/engine/EngineOmegaContent.cpp
    src/engine/EngineOmegaAdd.cpp
    src/engine/EngineOmegaAppearance.cpp
    src/engine/EngineOmegaChrome.cpp
    src/engine/EngineOmegaOutline.cpp
    # 0.3.4 plugins: o interpretador usa exceções por dentro (throw do script,
    # limites); as fronteiras públicas dele e do runtime nunca lançam.
    src/engine/EnginePluginsV2.cpp
    src/plugins/PluginEffects.cpp
    src/plugins/PluginRuntime.cpp
    src/plugins/script/ScriptParser.cpp
    src/plugins/script/ScriptInterp.cpp
    src/plugins/script/ScriptBuiltins.cpp
    src/engine/EngineImageSequence.cpp
    src/media/ImageSequence.cpp
    src/media/ImageCache.cpp
    src/engine/EnginePsd.cpp
    src/engine/EngineRoto.cpp
    src/render/RendererRoto.cpp
    # 0.4.5 Remover fundo: worker, arquivo das mascaras e alocacoes por quadro.
    src/ai/BackgroundRemoval.cpp
    src/engine/EngineBgRemove.cpp
    src/engine/EngineImageEnhance.cpp
    src/render/RendererBgRemove.cpp
    # 0.3.0: o refinamento da borda cria threads (falha sem memória vira menos threads).
    src/ai/RotoRefine.cpp
    src/project/Psd.cpp
    src/project/Project.cpp
    src/command/History.cpp
    src/timeline/Composition.cpp
    src/timeline/Timeline.cpp
    src/scene3d/EnvironmentJob.cpp
    # 1.2.6: letras do texto 3D em threads (criar thread pode falhar: menos threads).
    src/scene3d/Text3D.cpp
    # 1.2.6: ambiente 3D sem memória (final: ~120 MB no pico) volta por EnvironmentJob como falha.
    src/scene3d/Environment.cpp
    # 1.2.6: ORM de 8K sem memória vira material sem os mapas, não fechamento.
    src/scene3d/PbrArchive.cpp
    # 1.2.6: linhas em threads (terreno, estúdio, ampliação): sem thread livre, menos threads.
    src/scene3d/Terrain.cpp
    src/scene3d/StudioEnvironment.cpp
    src/hyper/HyperTurbo.cpp
)
# 0.5.2 armazenamento: leitura de projetos e varredura de pastas devolvem Status.
list(APPEND AUREA_IMPORT_BOUNDARIES src/project/MediaStorage.cpp src/engine/EngineStorage.cpp)
list(APPEND AUREA_IMPORT_BOUNDARIES src/engine/EngineAeImport.cpp src/project/AeProject.cpp src/project/AeProjectSource.cpp)
# 1.2.6: abrir decoder com o processo no limite de threads vira open recusado (tenta de novo).
list(APPEND AUREA_IMPORT_BOUNDARIES src/media/MediaManager.cpp src/media/VideoSource.cpp)
# 1.0.8: religar mídia (varredura de pastas) e separar o rig em partes (alocação grande).
list(APPEND AUREA_IMPORT_BOUNDARIES src/media/MediaRelink.cpp src/engine/EngineFaceRigParts.cpp)
# Aurea Live2D: redes e autotrace alocam; quem chama traduz em Status.
list(APPEND AUREA_IMPORT_BOUNDARIES src/ai/TinyNet.cpp src/character/FaceTrack.cpp src/character/AnimeFace.cpp src/character/CharacterTrace.cpp
    src/character/CharacterScan.cpp src/character/AnimeParts.cpp src/character/BodyPose.cpp src/character/AutoRig.cpp src/effects/FaceRigParts.cpp src/effects/FaceRigPartEdit.cpp src/effects/FaceRigLimbs.cpp src/engine/EngineFaceRig.cpp
    src/engine/EngineCharacter.cpp)
# AutoRig 3D: a thread do job e a cópia do modelo inteiro viram erro na tela.
list(APPEND AUREA_IMPORT_BOUNDARIES src/engine/EngineAutoRig.cpp)
# Rastreio de movimento: sem thread livre vira falha no painel.
list(APPEND AUREA_IMPORT_BOUNDARIES src/engine/EngineMotion.cpp)
list(APPEND AUREA_IMPORT_BOUNDARIES src/engine/EngineAreaDeepLight.cpp src/engine/EngineDepthScene.cpp)
list(APPEND AUREA_IMPORT_BOUNDARIES src/export/ExportRecovery.cpp src/export/ExportCheckpoint.cpp src/export/ExportSinkStartup.cpp
    src/export/FFmpegExportSink.cpp src/export/AndroidVideoEncoder.cpp src/export/AppleVideoEncoder.cpp
    src/export/OfflineAudioSnapshot.cpp src/export/OfflineAudioBlockSource.cpp)
# Limpeza de som: a falta de memória e de disco vira Status (sem exceção solta no Android).
list(APPEND AUREA_IMPORT_BOUNDARIES src/audio/clean/CleanPipeline.cpp src/audio/clean/CleanNet.cpp
    src/audio/clean/CleanSpeech.cpp src/audio/clean/CleanVoiceNet.cpp src/audio/clean/CleanSplitNet.cpp src/engine/EngineAudioClean.cpp)
# AureaHyper: a fronteira das etapas (alocação de quadros, registro de redes,
# JSON do medidor, job) traduz exceção em Status.
list(APPEND AUREA_IMPORT_BOUNDARIES src/hyper/Hyper.cpp src/hyper/HyperRegistry.cpp src/hyper/HyperGraph.cpp
    src/hyper/HyperPlan.cpp src/hyper/HyperAnalysis.cpp src/hyper/HyperStabilize.cpp src/engine/EngineHyper.cpp
    ${AUREA_HYPER_NEURAL_SOURCES})
if(MSVC)
    set_source_files_properties(${AUREA_IMPORT_BOUNDARIES} PROPERTIES COMPILE_OPTIONS /EHsc)
else()
    set_source_files_properties(${AUREA_IMPORT_BOUNDARIES} PROPERTIES COMPILE_OPTIONS -fexceptions)
endif()
target_compile_options(aurea_core PRIVATE
    $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-O3>
    $<$<AND:$<CONFIG:RelWithDebInfo>,$<CXX_COMPILER_ID:GNU,Clang,AppleClang>>:-O2 -g>
    $<$<AND:$<CONFIG:Release>,$<CXX_COMPILER_ID:MSVC>>:/O2>
)

if(AUREA_ENABLE_SANITIZE AND NOT MSVC AND NOT ANDROID AND NOT AUREA_PLATFORM_IOS)
    target_compile_options(aurea_core PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(aurea_core PRIVATE -fsanitize=address,undefined)
endif()

# `pthread` separado só no Linux/macOS de host. No Android e no iOS as threads
# vivem na libc, e pedir -lpthread quebra o link.
if(NOT MSVC AND NOT ANDROID AND NOT AUREA_PLATFORM_IOS)
    find_package(Threads REQUIRED)
    target_link_libraries(aurea_core PUBLIC Threads::Threads)
endif()

# -----------------------------------------------------------------------------
# aurea_vulkan — backend Vulkan (Android e host de testes).
#
# No Android os cabeçalhos vêm do sysroot do NDK. No host: VULKAN_SDK, ou os
# cabeçalhos do NDK declarado em android/local.properties (os mesmos que o
# aparelho usa). A biblioteca é carregada em runtime (VulkanLoader), então o
# host não precisa de SDK instalado — só do driver da GPU.
# -----------------------------------------------------------------------------
set(AUREA_HAS_VULKAN OFF)
set(AUREA_VULKAN_INCLUDE "")
if(AUREA_PLATFORM_ANDROID)
    set(AUREA_HAS_VULKAN ON)
elseif(AUREA_PLATFORM_HOST)
    if(AUREA_VULKAN_HEADERS AND EXISTS "${AUREA_VULKAN_HEADERS}/vulkan/vulkan.h")
        set(AUREA_VULKAN_INCLUDE "${AUREA_VULKAN_HEADERS}")
    elseif(DEFINED ENV{VULKAN_SDK} AND EXISTS "$ENV{VULKAN_SDK}/Include/vulkan/vulkan.h")
        set(AUREA_VULKAN_INCLUDE "$ENV{VULKAN_SDK}/Include")
    elseif(AUREA_GLSLC)
        # glslc do NDK: <ndk>/shader-tools/<host>/glslc → sysroot ao lado.
        get_filename_component(_ndk_root "${AUREA_GLSLC}" DIRECTORY)
        get_filename_component(_ndk_root "${_ndk_root}" DIRECTORY)
        get_filename_component(_ndk_root "${_ndk_root}" DIRECTORY)
        file(GLOB _sysroots "${_ndk_root}/toolchains/llvm/prebuilt/*/sysroot/usr/include")
        foreach(_s IN LISTS _sysroots)
            if(EXISTS "${_s}/vulkan/vulkan.h")
                # Só as pastas do Vulkan, copiadas para o build: incluir o
                # sysroot inteiro traria a libc do Android (bionic) por cima da
                # libc do host, e nada mais compilaria.
                set(_iso "${CMAKE_CURRENT_BINARY_DIR}/generated/vulkan-headers")
                file(COPY "${_s}/vulkan" DESTINATION "${_iso}")
                if(EXISTS "${_s}/vk_video")
                    file(COPY "${_s}/vk_video" DESTINATION "${_iso}")
                endif()
                set(AUREA_VULKAN_INCLUDE "${_iso}")
                break()
            endif()
        endforeach()
    endif()
    if(AUREA_VULKAN_INCLUDE)
        set(AUREA_HAS_VULKAN ON)
        message(STATUS "Aurea: backend Vulkan no host (cabecalhos em ${AUREA_VULKAN_INCLUDE})")
    else()
        message(STATUS "Aurea: sem cabecalhos Vulkan no host — testes de GPU desligados")
    endif()
endif()

if(AUREA_HAS_VULKAN)
    add_library(aurea_vulkan STATIC
        gpu/vulkan/VulkanLoader.cpp
        gpu/vulkan/VulkanCommon.cpp
        gpu/vulkan/VulkanDevice.cpp
        gpu/vulkan/VulkanSwapchain.cpp
        gpu/vulkan/VulkanResources.cpp
        gpu/vulkan/VulkanCommands.cpp
    )
    target_include_directories(aurea_vulkan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/gpu/vulkan)
    if(AUREA_VULKAN_INCLUDE)
        # SYSTEM: os avisos dos cabeçalhos do Khronos não são nossos.
        target_include_directories(aurea_vulkan SYSTEM PUBLIC "${AUREA_VULKAN_INCLUDE}")
    endif()
    target_link_libraries(aurea_vulkan PUBLIC aurea_core)
    target_compile_definitions(aurea_vulkan PUBLIC VK_NO_PROTOTYPES=1
        $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>)
    if(AUREA_PLATFORM_ANDROID)
        target_compile_definitions(aurea_vulkan PUBLIC VK_USE_PLATFORM_ANDROID_KHR=1)
        target_link_libraries(aurea_vulkan PUBLIC android dl)
    elseif(WIN32)
        target_compile_definitions(aurea_vulkan PUBLIC VK_USE_PLATFORM_WIN32_KHR=1 NOMINMAX WIN32_LEAN_AND_MEAN)
        target_link_libraries(aurea_vulkan PUBLIC user32)
    elseif(NOT WIN32)
        target_link_libraries(aurea_vulkan PUBLIC ${CMAKE_DL_LIBS})
    endif()
    target_compile_options(aurea_vulkan PRIVATE ${AUREA_WARNINGS}
        # `VkX info{VK_STRUCTURE_TYPE_X}` zera o resto de propósito (idioma do Vulkan).
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wno-missing-field-initializers>)
endif()

if(AUREA_PLATFORM_HOST AND TARGET aurea_vulkan)
    add_executable(aurea_transition_preview_renderer EXCLUDE_FROM_ALL tools/transition_preview_renderer.cpp)
    target_link_libraries(aurea_transition_preview_renderer PRIVATE aurea_vulkan)
    if(MSVC)
        target_link_libraries(aurea_transition_preview_renderer PRIVATE dbghelp)
    endif()
    # Quadros reais dos presets de texto para os cartões (tools/build_text_preset_previews.py).
    add_executable(aurea_text_preset_preview_renderer EXCLUDE_FROM_ALL tools/text_preset_preview_renderer.cpp)
    target_link_libraries(aurea_text_preset_preview_renderer PRIVATE aurea_vulkan)
    if(MSVC)
        target_link_libraries(aurea_text_preset_preview_renderer PRIVATE dbghelp)
    endif()
endif()

# -----------------------------------------------------------------------------
# aurea — a .so que o Android carrega. A ponte não entra no núcleo: o núcleo
# compila sem <jni.h>, senão deixa de rodar nos testes.
# -----------------------------------------------------------------------------
if(AUREA_PLATFORM_ANDROID)
    option(AUREA_ANDROID_GLES_PROBE "Build the on-device ES shader regression executable" OFF)
    if(AUREA_ANDROID_GLES_PROBE)
        add_executable(aurea_gles_probe tests/android_gles_probe.cpp)
        target_link_libraries(aurea_gles_probe PRIVATE EGL GLESv3)
    endif()
    option(AUREA_GPU_GLES "Build the OpenGL ES fallback backend" ON)
    if(AUREA_GPU_GLES)
        add_subdirectory(gpu/gles)
    endif()
    option(AUREA_ANDROID_MEDIA_PROBE "Build the on-device decoder regression executable" OFF)
    if(AUREA_ANDROID_MEDIA_PROBE)
        add_executable(aurea_media_probe tests/android_media_probe.cpp platform/android/MediaCodecSource.cpp
                       platform/android/GlVideoBridge.cpp)
        target_include_directories(aurea_media_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/platform/android)
        target_link_libraries(aurea_media_probe PRIVATE aurea_core android log mediandk EGL GLESv3)
        add_executable(aurea_gl_video_color_probe tests/android_gl_video_color_probe.cpp
                       platform/android/GlVideoBridge.cpp)
        target_include_directories(aurea_gl_video_color_probe PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/platform/android)
        target_link_libraries(aurea_gl_video_color_probe PRIVATE aurea_core android log dl EGL GLESv3)
    endif()
    add_library(aurea SHARED
        platform/android/aurea_jni.cpp
        platform/android/MediaCodecSource.cpp
        platform/android/GlVideoBridge.cpp
        platform/android/AAudioOutput.cpp
    )
    # Sem thread livre, a reabertura da saída de som vira aviso (e o vigia tenta de novo), não abort.
    set_source_files_properties(platform/android/AAudioOutput.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)
    target_include_directories(aurea PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/platform/android)
    # `mediandk` é o MediaCodec/MediaExtractor/ImageReader: sem ele não há
    # decode de hardware. `android` dá ANativeWindow e AHardwareBuffer.
    # EGL + GLESv3: amostragem YUV explícita no caminho GL do vídeo.
    target_link_libraries(aurea PRIVATE aurea_core aurea_vulkan android log mediandk aaudio jnigraphics EGL GLESv3)
    if(AUREA_GPU_GLES)
        target_link_libraries(aurea PRIVATE aurea_gles)
        target_compile_definitions(aurea PRIVATE AUREA_GPU_GLES=1)
    endif()
    target_compile_options(aurea PRIVATE $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -fno-exceptions>)
    set_target_properties(aurea PROPERTIES OUTPUT_NAME "aurea" PREFIX "lib")
    # Páginas de 16 KB (exigência do Google Play para apps com alvo Android 15+):
    # os segmentos LOAD da .so alinhados em 16384. O NDK r28 já faz isso por
    # padrão no arm64; explícito para não depender do padrão do NDK e cobrir
    # também o armeabi-v7a.
    target_link_options(aurea PRIVATE -Wl,-z,max-page-size=16384)
    # 1.0.6 (peso): relocações dinâmicas compactadas (formato APS2 do Android,
    # lido pelo linker do sistema desde o API 23; o piso é 26). A .rela.dyn do
    # arm64 caía de ~1 MB para ~0,1 MB por ABI sem mudar código nem símbolos.
    # Só no link: não recompila nada. (RELR exigiria API 28+/30.)
    if(ANDROID_PLATFORM_LEVEL GREATER_EQUAL 23 OR CMAKE_SYSTEM_VERSION GREATER_EQUAL 23)
        target_link_options(aurea PRIVATE -Wl,--pack-dyn-relocs=android)
    endif()

    option(AUREA_ANDROID_SCENE_BENCHMARK "Build isolated on-device Vulkan/GLES scene performance probes" OFF)
    if(AUREA_ANDROID_SCENE_BENCHMARK)
        foreach(_backend IN ITEMS vulkan gles)
            if(_backend STREQUAL "gles" AND NOT AUREA_GPU_GLES)
                continue()
            endif()
            set(_probe_target "aurea_scene_${_backend}_probe")
            add_executable(${_probe_target} tests/android_scene_performance_probe.cpp)
            target_link_libraries(${_probe_target} PRIVATE aurea_${_backend} android log mediandk aaudio EGL GLESv3)
            target_compile_options(${_probe_target} PRIVATE -fno-rtti -fno-exceptions)
            if(_backend STREQUAL "vulkan")
                target_compile_definitions(${_probe_target} PRIVATE AUREA_PROBE_VULKAN=1)
            endif()
        endforeach()
    endif()

    option(AUREA_ANDROID_RUNTIME_TESTS "Build native Vulkan/GLES regression tests for a connected device" OFF)
    if(AUREA_ANDROID_RUNTIME_TESTS)
        # Texto e formato do projeto, sem GPU: rodam no emulador por adb.
        add_executable(aurea_text_device_tests tests/main.cpp tests/test_text_animator_pro.cpp
            tests/test_text_animator_universal.cpp tests/test_text.cpp tests/test_serialization.cpp)
        target_link_libraries(aurea_text_device_tests PRIVATE aurea_vulkan android log)
        target_compile_options(aurea_text_device_tests PRIVATE -fno-rtti -fno-exceptions)
        target_compile_definitions(aurea_text_device_tests PRIVATE
            AUREA_GOLDEN_DIR="/data/local/tmp/aurea-tests/golden"
            AUREA_TEST_DATA_DIR="/data/local/tmp/aurea-tests/data"
            AUREA_APP_PRESETS_DIR="/data/local/tmp/aurea-tests/presets"
            AUREA_TEST_FONTS_DIR="/data/local/tmp/aurea-tests/engine/assets/fonts")
        set(_aurea_runtime_tests
            tests/main.cpp tests/test_gpu.cpp tests/test_motion_blur.cpp tests/test_render.cpp
            tests/test_media.cpp tests/test_engine.cpp tests/test_real_camera.cpp tests/test_mesh_warp_keys.cpp tests/test_motion_geometry.cpp
            tests/test_export.cpp tests/test_export_scheduler.cpp
            tests/test_export_recovery.cpp tests/test_export_sink_startup.cpp tests/test_aac_output_integrity.cpp
            tests/test_scene_environment_jobs.cpp tests/test_morph_deformation.cpp
            tests/test_ground_placement.cpp tests/test_yuv_layout.cpp tests/test_p010_upload.cpp tests/test_memory.cpp
            tests/test_proxy.cpp tests/test_ffmpeg_export.cpp platform/android/MediaCodecSource.cpp
            platform/android/GlVideoBridge.cpp)
        foreach(_backend IN ITEMS vulkan gles)
            if(_backend STREQUAL "gles" AND NOT AUREA_GPU_GLES)
                continue()
            endif()
            set(_test_target "aurea_${_backend}_runtime_tests")
            add_executable(${_test_target} ${_aurea_runtime_tests})
            target_include_directories(${_test_target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/platform/android)
            target_link_libraries(${_test_target} PRIVATE aurea_${_backend} android log mediandk aaudio EGL GLESv3)
            target_compile_options(${_test_target} PRIVATE -fno-rtti -fno-exceptions)
            target_compile_definitions(${_test_target} PRIVATE AUREA_TEST_VULKAN=1
                AUREA_GOLDEN_DIR="/data/local/tmp/aurea-codex/tests/golden"
                AUREA_TEST_DATA_DIR="/data/local/tmp/aurea-codex/tests/data"
                AUREA_APP_PRESETS_DIR="/data/local/tmp/aurea-codex/tests/presets")
            if(_backend STREQUAL "gles")
                target_compile_definitions(${_test_target} PRIVATE AUREA_TEST_GLES=1)
            endif()
        endforeach()
    endif()
endif()

# -----------------------------------------------------------------------------
# Testes (host)
# -----------------------------------------------------------------------------
if(AUREA_BUILD_TESTS AND NOT ANDROID AND NOT AUREA_PLATFORM_IOS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(WIN32 AND NOT AUREA_PLATFORM_ANDROID)
    option(AUREA_BUILD_DESKTOP "Build the Windows desktop editor" OFF)
    if(AUREA_BUILD_DESKTOP)
        add_subdirectory(platform/windows)
    endif()
    # Aurea PC: a MESMA ponte JNI do Android (platform/android/aurea_jni.cpp)
    # numa aurea.dll que a interface Compose Desktop (JVM) carrega. A prévia
    # vai para imagens do motor lidas pela UI (apresentação no host).
    option(AUREA_BUILD_DESKTOP_JNI "Build aurea.dll (JNI bridge) for the Compose Desktop UI" OFF)
    if(AUREA_BUILD_DESKTOP_JNI)
        add_subdirectory(platform/desktop)
    endif()
endif()
