# =============================================================================
#  Redes do "Limpar som" (src/audio/clean/CleanNet.hpp), embutidas no binário como
#  os outros modelos. Procedência, licenças e receita: assets/audio/README.md.
#  Incluído depois de cmake/AureaNcnn.cmake (a divisão roda no ncnn).
# =============================================================================
# A licença dos pesos do Spleeter não está totalmente confirmada
# (assets/audio/NOTICE-Spleeter.txt). Desligado, "Separar voz e música" usa a conta
# própria; nada mais depende dele.
option(AUREA_AUDIO_SPLIT_NET "Separar voz e musica com a rede do Spleeter" ON)
set(audio_net_root "${CMAKE_CURRENT_SOURCE_DIR}/assets/audio")
set(audio_net_ids ruido-voz)
set(audio_net_defs AUREA_AUDIO_NETS=1)
if(AUREA_AUDIO_SPLIT_NET AND EXISTS "${audio_net_root}/divisao-voz.anet")
    list(APPEND audio_net_ids divisao-voz)
    set_source_files_properties(src/audio/clean/CleanSplitNet.cpp PROPERTIES COMPILE_DEFINITIONS AUREA_AUDIO_SPLIT_NET=1)
endif()
set(audio_net_sha_ruido-voz 90a1eeaf1059e5bf011602a9f40aa05d21ea4b2e74af6a2ec2acb977f04aad98)
set(audio_net_sha_divisao-voz f486245450354069013449502f8bf946e1d47a26b06531399520da02626c87c8)
set(audio_net_files "")
foreach(id IN LISTS audio_net_ids)
    file(SHA256 "${audio_net_root}/${id}.anet" actual_sha)
    if(NOT actual_sha STREQUAL "${audio_net_sha_${id}}")
        message(FATAL_ERROR "Rede do Limpar som com checksum errado: ${id}.anet")
    endif()
    list(APPEND audio_net_files "${audio_net_root}/${id}.anet")
endforeach()
set(audio_nets_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/AudioNets.cpp")
if(MSVC)
    string(REPLACE ";" "|" audio_net_list "${audio_net_ids}")
    add_custom_command(OUTPUT "${audio_nets_cpp}"
        COMMAND "${CMAKE_COMMAND}" "-DROOT=${audio_net_root}" "-DIDS=${audio_net_list}" "-DOUTPUT=${audio_nets_cpp}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedAudioNets.cmake"
        DEPENDS ${audio_net_files} "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedAudioNets.cmake"
        VERBATIM)
else()
    set(AUREA_AUDIO_ASM "")
    set(AUREA_AUDIO_DECL "")
    set(AUREA_AUDIO_TABLE "")
    set(index 0)
    foreach(id IN LISTS audio_net_ids)
        set(sym "aurea_audio_net_${index}")
        string(APPEND AUREA_AUDIO_ASM "    \".p2align 4\\n\" AUREA_AUDIO_LABEL(\"${sym}\") \".incbin \\\"${audio_net_root}/${id}.anet\\\"\\n\" AUREA_AUDIO_LABEL(\"${sym}_end\") \".byte 0\\n\"\n")
        string(APPEND AUREA_AUDIO_DECL "extern \"C\" const unsigned char ${sym}[];\nextern \"C\" const unsigned char ${sym}_end[];\n")
        string(APPEND AUREA_AUDIO_TABLE "    {\"${id}\", ${sym}, ${sym}_end},\n")
        math(EXPR index "${index} + 1")
    endforeach()
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/cmake/AudioNets.incbin.cpp.in" "${audio_nets_cpp}" @ONLY)
    set_source_files_properties("${audio_nets_cpp}" PROPERTIES OBJECT_DEPENDS "${audio_net_files}")
endif()
target_sources(aurea_core PRIVATE "${audio_nets_cpp}")
set_source_files_properties(src/audio/clean/CleanNet.cpp PROPERTIES COMPILE_DEFINITIONS "${audio_net_defs}")
