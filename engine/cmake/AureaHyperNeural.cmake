# =============================================================================
#  AureaHyper — as redes Lite/Max (src/hyper/neural/**).
#
#  Os fontes entram pelo GLOB do CMakeLists.txt. Aqui: os modelos embutidos
#  (engine/assets/hyper, receita em tools/hyper_models.py; licenças e hashes
#  nos manifest.json) e as exceções que a fronteira do ncnn traduz em Status.
#  Incluído por cmake/AureaNcnn.cmake (depois do alvo ncnn existir).
# =============================================================================
set(hyper_asset_root "${CMAKE_CURRENT_SOURCE_DIR}/assets/hyper")
# Optional neural cleanup and interpolation. Detail has no packaged weights.
# GFPGAN is downloaded separately for the optional face tool.
set(AUREA_HYPER_ASSETS
    realesr-general-x4v3/srvgg-x4.param realesr-general-x4v3/x4v3.bin16 realesr-general-x4v3/wdn-x4v3.bin16
    rife-v4.6/flownet.param rife-v4.6/flownet.bin
    # AureaEnchance Image 1.0 (fotos): tools/photo_enhance_model.py.
    realesrgan-x4plus/x4plus-fp16.param realesrgan-x4plus/x4plus-fp16.bin
    # Aurea Live2D (rosto, expressoes, partes da pessoa): assets/character/README.md.
    ../character/face-detector.tnet ../character/face-landmarks.tnet
    ../character/face-blendshapes.tnet ../character/person-parts.tnet
    ../character/anime-landmarks.tnet ../character/anime-face.casc
    ../character/body-joints.param ../character/body-joints.bin
    ../character/inpaint.param ../character/inpaint.bin
    ../character/anime-parts.param ../character/anime-parts.bin)
foreach(entry
        "face-detector.tnet=f387d7fcb33edfdb01ed8d672fc289ddc0c95a520d31179f74fd72f2acfc039d"
        "face-landmarks.tnet=84aaeb91dd8b383bba622b4ba7ef106e493d922cbaa02ead577bc345adbe9e0c"
        "face-blendshapes.tnet=3f3135b51b6b6f6337315a9bc1bc4e82dde471fe820be83acda21d4a7e21d995"
        "person-parts.tnet=4509ff3c97ef390f5577f68761eb7eb19f433844cae1bc78ba232044f643ab2f"
        "anime-landmarks.tnet=0c15c1f247f1ce515c050ffe82b934783b22d79054aa3ee5c212776d3335477a"
        "anime-face.casc=dbe4aa8ce94b9c693bdc6da999420907176b68ee25f024ed053091c3b7f1be49"
        "body-joints.param=6ac84f1c20562df2448cc4436312d5e820834421f1a5758e86153039068d519c"
        "body-joints.bin=ea52d13f401f78bbec525af316a2d3b0574020a8b39658b73378d9ab7051a460"
        "inpaint.param=71af1f59e02497eb5dc747eae88ae533715f8fd7d75206ab317df324944df0ae"
        "inpaint.bin=f451aa2db922132cb86b1f914c2cfcad4dc87f71f8ee1ff8d0f6fa26ebab7b1f"
        "anime-parts.param=566f6bed6f296a33ca43845bbd19249eec09e8203ef8c9e6c6019253532a257c"
        "anime-parts.bin=256668523ba6283bb51cb1ecb6c26ab3b9ee17e43f4908640f86046743c302aa")
    string(REPLACE "=" ";" pair "${entry}")
    list(GET pair 0 character_file)
    list(GET pair 1 character_sha)
    file(SHA256 "${CMAKE_CURRENT_SOURCE_DIR}/assets/character/${character_file}" actual_sha)
    if(NOT actual_sha STREQUAL character_sha)
        message(FATAL_ERROR "Modelo do Aurea Live2D com checksum errado: ${character_file}")
    endif()
endforeach()
set(hyper_asset_paths "")
foreach(rel IN LISTS AUREA_HYPER_ASSETS)
    list(APPEND hyper_asset_paths "${hyper_asset_root}/${rel}")
endforeach()
set(hyper_assets_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/HyperAssets.cpp")
if(MSVC)
    string(REPLACE ";" "|" hyper_asset_list "${AUREA_HYPER_ASSETS}")
    add_custom_command(OUTPUT "${hyper_assets_cpp}"
        COMMAND "${CMAKE_COMMAND}" "-DROOT=${hyper_asset_root}" "-DFILES=${hyper_asset_list}" "-DOUTPUT=${hyper_assets_cpp}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedHyperAssets.cmake"
        DEPENDS ${hyper_asset_paths} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedHyperAssets.cmake"
        VERBATIM)
else()
    # Clang/GCC (Android, iOS): os bytes entram no objeto pelo `.incbin` do
    # montador, sem array C++ gigante (como cmake/AiDepthModel.incbin.cpp.in).
    set(AUREA_HYPER_ASM "")
    set(AUREA_HYPER_DECL "")
    set(AUREA_HYPER_TABLE "")
    set(index 0)
    foreach(rel IN LISTS AUREA_HYPER_ASSETS)
        set(sym "aurea_hyper_asset_${index}")
        string(APPEND AUREA_HYPER_ASM "    \".p2align 4\\n\" AUREA_HYPER_LABEL(\"${sym}\") \".incbin \\\"${hyper_asset_root}/${rel}\\\"\\n\" AUREA_HYPER_LABEL(\"${sym}_end\") \".byte 0\\n\"\n")
        string(APPEND AUREA_HYPER_DECL "extern \"C\" const unsigned char ${sym}[];\nextern \"C\" const unsigned char ${sym}_end[];\n")
        string(APPEND AUREA_HYPER_TABLE "    {\"${rel}\", ${sym}, ${sym}_end},\n")
        math(EXPR index "${index} + 1")
    endforeach()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/HyperAssets.incbin.cpp.in" "${hyper_assets_cpp}" @ONLY)
    # O scan de dependências do compilador não vê as entradas do .incbin.
    set_source_files_properties("${hyper_assets_cpp}" PROPERTIES OBJECT_DEPENDS "${hyper_asset_paths}")
endif()
target_sources(aurea_core PRIVATE "${hyper_assets_cpp}")
# A fronteira com o ncnn (alocação de vetores/modelos) traduz exceções em
# Status, como src/ai/*.cpp; o resto do núcleo segue sem exceções.
file(GLOB_RECURSE hyper_neural_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/hyper/neural/*.cpp)
if(MSVC)
    set_source_files_properties(${hyper_neural_sources} PROPERTIES COMPILE_OPTIONS /EHsc)
else()
    set_source_files_properties(${hyper_neural_sources} PROPERTIES COMPILE_OPTIONS -fexceptions)
endif()
