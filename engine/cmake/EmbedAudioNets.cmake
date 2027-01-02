# As redes do "Limpar som" para o MSVC (sem `.incbin`): o gerador do AureaHyper com
# o nome da função daqui.
#   -DROOT=<engine/assets/audio> -DIDS=<a|b> -DOUTPUT=<.cpp>
string(REPLACE "|" ";" ids "${IDS}")
set(FILES "")
foreach(id IN LISTS ids)
    list(APPEND FILES "${id}.anet")
endforeach()
string(REPLACE ";" "|" FILES "${FILES}")
set(final "${OUTPUT}")
set(OUTPUT "${final}.tmp")
include("${CMAKE_CURRENT_LIST_DIR}/EmbedHyperAssets.cmake")
file(READ "${OUTPUT}" text)
string(REPLACE "aurea_hyper_embedded_lookup" "aurea_audio_net_lookup" text "${text}")
foreach(id IN LISTS ids)
    string(REPLACE "{\"${id}.anet\"" "{\"${id}\"" text "${text}")
endforeach()
file(WRITE "${final}" "${text}")
file(REMOVE "${OUTPUT}")
