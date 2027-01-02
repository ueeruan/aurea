# =============================================================================
#  Testes do motor.
#
#  Rodam no HOST, sem GPU e sem janela. Isso é deliberado: a timeline, a
#  animação, os comandos, o grafo de um frame (com backend falso) e a
#  serialização precisam funcionar sem backend gráfico — e é o que permite ao
#  CI verificar cada mudança sem aparelho na mão.
#
#  Os mesmos arquivos de teste compilam para Android e iOS; o alvo `aurea_tests`
#  é só uma conveniência para rodar rápido durante o desenvolvimento.
# =============================================================================
add_executable(aurea_tests
    main.cpp
    test_mockups.cpp
    test_regression_2128.cpp
    test_text_animator_pro.cpp
    test_text_animator_universal.cpp
    test_text_motion.cpp
    test_reference_video.cpp
    test_regression_2129.cpp
    test_regression_2130.cpp
    test_regression_2132.cpp
    test_regression_2133.cpp
    test_regression_2134.cpp
    test_math.cpp
    test_real_camera.cpp
    test_palette.cpp
    test_mesh_warp_keys.cpp
    test_puppet_solver.cpp
    test_puppet_rig.cpp
    test_deformers.cpp        # 1.2.0 F9: deformadores estilo Live2D
    test_animation.cpp
    test_core.cpp
    test_timeline.cpp
    test_render.cpp
    test_prerender_cache.cpp
    test_prerender_plan.cpp   # 1.0.2 Pre Render & Pre Export: qualidade, cabe ~Xs, livro por trecho
    test_storage.cpp
    test_media_relink.cpp   # 1.0.8: mídia ausente religada antes do erro 18
    test_motion_blur.cpp
    test_serialization.cpp
    test_engine.cpp
    test_media.cpp
    test_proxy.cpp
    test_ai.cpp
    test_hyper_neural.cpp
    test_upscale_color.cpp
    test_yuv_layout.cpp
    test_p010_upload.cpp
    test_export_sink_startup.cpp
    test_export_pixel_copy.cpp
    test_aac_output_integrity.cpp
    test_gpu.cpp
    test_flow_live_action.cpp
    test_flow_plugin_oracle.cpp
    test_flow_time_migrate.cpp
    test_scene3d.cpp
    test_pbr_texture_set.cpp
    test_scene_environment_jobs.cpp
    test_morph_deformation.cpp
    test_ground_placement.cpp
    test_model_budget.cpp
    test_text3d.cpp
    test_text3d_anim.cpp
    test_text3d_shared.cpp
    test_text3d_cartoon.cpp
    test_raytracing.cpp
    test_object_light_keys.cpp
    test_hdri.cpp
    test_cube_lut.cpp
    test_transform3d_keys.cpp
    test_scene_pick.cpp
    test_assistant.cpp
    test_mcp_tools.cpp
    test_beta_heavy.cpp
    test_camera_lens.cpp
    test_scene_param_keys.cpp
    test_builtin_property_schema.cpp
    test_effect3d_sweep.cpp
    test_explode3d.cpp
    test_scene3d_tools.cpp
    test_force_field3d.cpp
    test_audio.cpp
    test_audio_fx.cpp
    test_audio_plugins.cpp
    test_audio_transport.cpp
    test_captions.cpp
    test_autoedit.cpp         # 1.0.8 Edição automática
    test_lyric_edit.cpp       # 1.2.0 Biblioteca de edits (edit de letra)
    test_captions_quality.cpp
    test_cliptime.cpp
    test_omega_timeline.cpp
    test_omega_content.cpp
    test_vector3d_points.cpp  # pontos do vetor 3D no palco (raio × plano)
    test_omega_appearance.cpp
    test_ae_compositing.cpp   # AE compositing: modos, máscaras, tímidas, preservar transparência, B1/B2/B3/B9
    test_ae_timeline.cpp      # timeline do AE: marcas de camada, área de trabalho, escalar/easy ease, alinhar
    test_ae_keys.cpp          # lote K: assistentes de keyframe, Lift/Extract, bézier automática/contínua, vagante, Motion Sketch
    test_ae_animation.cpp     # AE animation: texto-fonte, toComp/lookAt/sourceRectAtTime/comp(), auto-orientar, câmera de dois nós
    test_ae_layers.cpp        # AE layers: qualidade, clipe do modelo 3D, transições, B4/B8/B10
    test_material_lobes.cpp   # material avançado: extensões do arquivo, biblioteca, canais, v88, vidro na GPU
    test_model_panel.cpp      # painel do modelo 3D: visuais do material, Evolução/Repetir/Velocidade (v75)
    test_photo_enhance.cpp    # AureaEnchance Image 1.0
    test_audio_clean.cpp      # remover ruído, melhorar voz e separar voz da música
    test_audio_tools.cpp      # som em WAV e abaixar a música com a voz
    test_ae_assist.cpp        # lote X: áudio em keyframes
    test_ae_text_outline.cpp  # lote X: formas e máscaras a partir do texto
    test_vector_tree.cpp      # lote X: grupo vetorial em ordem livre, grupos de dentro, migração exata
    test_ae_masks.cpp         # lote M: nulos de caminhos, auto-trace, feather variável, RotoBezier, seção MaskRig
    test_omega_chrome.cpp
    test_omega_layer.cpp
    test_omega_effects.cpp
    test_omega_add.cpp
    test_omega_outline.cpp
    test_beats.cpp
    test_headbop_motion.cpp
    test_headbop.cpp          # 0.5.2 Headbop: rig e deformação
    test_face_rig.cpp         # Rig 2D de rosto: campo, grade e busca dos pontos
    test_face_rig_parts.cpp   # Rig 2D v2: separar em partes, preencher, mover
    test_edit.cpp
    test_ui_mode.cpp
    test_cut_mode.cpp
    test_plugins_v3.cpp
    test_export_attempts.cpp
    test_editor_reference.cpp
    test_trackball.cpp
    test_tracking.cpp
    test_motion_geometry.cpp
    test_cartoon_motion.cpp
    test_motion_extras.cpp
    test_tracking_flow.cpp
    test_text.cpp
    test_presets.cpp
    test_effect_categories.cpp
    test_alight_motion.cpp
    test_ae_import.cpp
    test_psd.cpp
    test_grid.cpp
    test_foreground.cpp
    test_roto.cpp
    test_bgremove.cpp
    test_expr.cpp
    test_expr_ae.cpp          # AE expressions (lote E): cor, footage, controles, caminhos, sampleImage, funções/vetores/objetos
    test_keyframe_shape.cpp
    test_vector.cpp
    test_vector_gpu.cpp
    test_vector_modifiers.cpp
    test_drawing_progress.cpp
    test_editing_tools.cpp
    test_export.cpp
    test_export_recovery.cpp
    test_export_content.cpp
    test_export_packet_log.cpp
    test_export_scheduler.cpp
    test_offline_frame_queue.cpp
    test_offline_audio.cpp
    test_image_export.cpp
    test_webp_export.cpp      # 1.2.5 WebP sem perda (animado)
    test_image_sequence.cpp
    test_project_settings.cpp
    test_perf.cpp
    test_timeline_scale.cpp
    test_stability.cpp
    test_memory.cpp
    test_perf_render.cpp
    test_perf_stress.cpp
    test_device.cpp
    test_address_space.cpp
    test_startup.cpp
    test_heavy.cpp
    test_i18n.cpp
    test_effect_sections.cpp
    test_project_package.cpp
    test_model_probe.cpp
    test_layer_anim.cpp
    test_rig.cpp
    test_mocap.cpp        # 0.3.6 Motion Capture (BETA)
    test_autorig.cpp      # 0.3.6 AutoRig 3D (BETA)
    test_character.cpp    # Aurea Live2D
    test_scene_mood.cpp   # Painel Ambiente 3D
    test_rig_skeleton.cpp # 0.4.5 Esqueleto 3D e Fantoche mais fáceis
    test_shape3d.cpp
    test_cloud3d.cpp      # 1.1.6 Nuvem 3D: kit de céu
    test_shape3d_split.cpp
    test_terrain.cpp      # 1.1.5 Terreno 3D procedural
    legacy/terrain_v1_reference.cpp  # 1.2.0: o terreno de antes (projeto antigo idêntico)
    test_plugins.cpp
    test_plugins_v2.cpp   # 0.3.4 plugins
    test_plugin_creator.cpp   # 1.2.5: criar plugin dentro do app
    test_hyper.cpp
)

target_include_directories(aurea_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}          # TestFramework.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src   # test_hyper.cpp: cabeçalhos privados do Hyper (grafo, plano, análise)
)

target_link_libraries(aurea_tests PRIVATE aurea_core)
set_source_files_properties(test_ae_import.cpp PROPERTIES
    INCLUDE_DIRECTORIES "${AUREA_ARCHIVE_INCLUDE_DIR}"
    COMPILE_DEFINITIONS LIBARCHIVE_STATIC)
# Motion Capture do Aurea PC: o PoseEstimator só existe no Windows (AureaNcnn.cmake).
if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
    target_sources(aurea_tests PRIVATE test_pose_estimator.cpp)
endif()
# Plugins: os testes conferem também a tradução SPIR-V → ESSL/MSL dos shaders
# de plugin (o mesmo tradutor dos backends GLES e Metal).
include(${PROJECT_SOURCE_DIR}/cmake/AureaShaderXlate.cmake)
target_link_libraries(aurea_tests PRIVATE aurea_shader_xlate)
target_compile_definitions(aurea_tests PRIVATE
    AUREA_PLUGIN_EXAMPLES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/plugins/examples")
if(TARGET aurea_ffmpeg)
    target_sources(aurea_tests PRIVATE test_ffmpeg_export.cpp)
    # Small device/host entry point for real codec and file verification. The
    # same production sink is linked; no encoder or muxer is substituted.
    add_executable(aurea_ffmpeg_export_tests main.cpp test_ffmpeg_export.cpp)
    target_include_directories(aurea_ffmpeg_export_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(aurea_ffmpeg_export_tests PRIVATE aurea_core aurea_ffmpeg)
    if(MSVC)
        target_link_libraries(aurea_ffmpeg_export_tests PRIVATE dbghelp)
        target_compile_options(aurea_ffmpeg_export_tests PRIVATE /utf-8)
    endif()
    add_test(NAME aurea_ffmpeg_export_tests COMMAND aurea_ffmpeg_export_tests FFmpegExport)
    set_tests_properties(aurea_ffmpeg_export_tests PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} TIMEOUT 600)
    # 1.0.2 "importar só o trecho cortado": remux do trecho, decoders na régua
    # do original e a seção SourceWindow, num executável pequeno.
    target_sources(aurea_tests PRIVATE test_media_cut.cpp)
    add_executable(aurea_media_cut_tests main.cpp test_media_cut.cpp)
    target_include_directories(aurea_media_cut_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(aurea_media_cut_tests PRIVATE aurea_core aurea_ffmpeg)
    if(MSVC)
        target_link_libraries(aurea_media_cut_tests PRIVATE dbghelp)
        target_compile_options(aurea_media_cut_tests PRIVATE /utf-8)
    endif()
    add_test(NAME aurea_media_cut_tests COMMAND aurea_media_cut_tests)
    set_tests_properties(aurea_media_cut_tests PROPERTIES
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR} TIMEOUT 600)
endif()
if(MSVC)
    # /bigobj: test_gpu.cpp junta dezenas de .inl e passa do limite de seções do .obj.
    target_compile_options(aurea_tests PRIVATE /MP2 /bigobj)
    target_link_options(aurea_tests PRIVATE /DEBUG)
    target_link_libraries(aurea_tests PRIVATE dbghelp)
endif()

# Os testes visuais usam o backend Vulkan real quando o host tem cabeçalhos
# (a GPU em si é verificada em runtime: sem driver, os testes avisam e pulam).
if(TARGET aurea_vulkan)
    target_link_libraries(aurea_tests PRIVATE aurea_vulkan)
    target_compile_definitions(aurea_tests PRIVATE AUREA_TEST_VULKAN=1)
endif()
target_compile_definitions(aurea_tests PRIVATE
    AUREA_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    AUREA_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    AUREA_APP_PRESETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../android/app/src/main/assets/presets"
    # Fase 8A: baseline de performance (AUREA_BENCH=baseline grava, =compare lê).
    AUREA_PERF_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../../docs/performance")

target_compile_options(aurea_tests PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /EHsc- /Zc:__cplusplus /utf-8>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -fno-exceptions>
)

target_compile_definitions(aurea_tests PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
)

if(NOT MSVC AND NOT ANDROID AND NOT AUREA_PLATFORM_IOS)
    find_package(Threads REQUIRED)
    target_link_libraries(aurea_tests PRIVATE Threads::Threads)
endif()

add_test(NAME aurea_engine_tests COMMAND aurea_tests)

# Os testes escrevem arquivos temporários no diretório de build, não no
# diretório do usuário. Rodar daqui deixa os temporários visíveis e apagáveis.
set_tests_properties(aurea_engine_tests PROPERTIES
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    # Includes real long-clip tracking and GPU/export regressions; the coherent
    # Windows audit already exceeds five minutes without a stalled test.
    TIMEOUT 1800
)
