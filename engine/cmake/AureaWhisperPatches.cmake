# Remendos no whisper.cpp/ggml fixado em AureaWhisper.cmake. Idempotentes, no
# mesmo molde do remendo do ncnn: cada um troca um trecho exato do arquivo
# baixado; se o commit fixado mudar e o trecho sumir, a configuração para aqui
# (e não na mão de quem transcreve).
function(aurea_patch_source file marker from to)
    file(READ "${file}" src)
    string(FIND "${src}" "${marker}" done)
    if(NOT done EQUAL -1)
        return()
    endif()
    string(REPLACE "${from}" "${to}" patched "${src}")
    if(patched STREQUAL src)
        message(FATAL_ERROR "whisper.cpp mudou: o remendo '${marker}' nao encontrou o trecho em ${file}")
    endif()
    file(WRITE "${file}" "${patched}")
endfunction()

set(_wsp "${aurea_whisper_SOURCE_DIR}/src/whisper.cpp")
set(_ggc "${aurea_whisper_SOURCE_DIR}/ggml/src/ggml-cpu/ggml-cpu.c")
set(_ggx "${aurea_whisper_SOURCE_DIR}/ggml/src/ggml-cpu/ggml-cpu.cpp")

# 1) 1.2.3 (2248): fim do áudio com menos de ~160 ms depois do último trecho
#    decodificado = até 7 colunas de atenção, e o filtro de mediana (largura 7)
#    abortava o app. O preenchimento por reflexo só precisa de mais colunas do
#    que MEIA largura; com menos que isso o original da OpenAI (timing.py) não
#    filtra. Mesma regra aqui.
aurea_patch_source("${_wsp}" "AUREA-1:" [==[    WHISPER_ASSERT(filter_width < a->ne[2]);
]==] [==[    // AUREA-1: trecho curto demais para o reflexo: sai sem filtrar.
    if (a->ne[2] <= filter_width/2) {
        for (int64_t i = 0; i < a->ne[0]; ++i)
            for (int64_t j = 0; j < a->ne[1]; ++j)
                for (int64_t k = 0; k < a->ne[2]; ++k)
                    whisper_set_f32_nd(dst, i, j, k, 0, whisper_get_f32_nd(a, i, j, k, 0));
        return;
    }
]==])

# 2) Menos de duas colunas não têm o que alinhar (e abortavam adiante), e os
#    128 MB do alinhamento podem não existir: nos dois casos os tokens ficam
#    sem t_dtw e valem os tempos t0/t1 do próprio modelo.
aurea_patch_source("${_wsp}" "AUREA-2:" [==[    // FIXME: Allocating mem everytime we call this func
]==] [==[    // AUREA-2: sem colunas ou sem memoria nao ha alinhamento; t_dtw fica em -1.
    if (n_frames < 4) {
        return;
    }
    std::unique_ptr<void, void (*)(void *)> aurea_dtw_mem(malloc(ctx->params.dtw_mem_size), free);
    if (!aurea_dtw_mem) {
        WHISPER_LOG_WARN("%s: no memory for the DTW alignment\n", __func__);
        return;
    }

    // FIXME: Allocating mem everytime we call this func
]==])
aurea_patch_source("${_wsp}" "aurea_dtw_mem.get()" [==[        /*.mem_buffer =*/ NULL,
        /*.no_alloc   =*/ false,
    };
    struct ggml_context * gctx = ggml_init(gparams);
]==] [==[        /*.mem_buffer =*/ aurea_dtw_mem.get(),
        /*.no_alloc   =*/ false,
    };
    struct ggml_context * gctx = ggml_init(gparams);
]==])
aurea_patch_source("${_wsp}" "AUREA-3:" [==[        WHISPER_LOG_INFO("DECODER FAILED\n");
        WHISPER_ASSERT(0);
]==] [==[        // AUREA-3: sem memoria para a passada extra do decoder: sem DTW, nao abort.
        WHISPER_LOG_WARN("%s: decoder failed, no DTW alignment\n", __func__);
        ggml_free(gctx);
        return;
]==])

# 3) Depois do último token o laço lia o segmento seguinte ao último.
aurea_patch_source("${_wsp}" "AUREA-4:" [==[            ++tok_i;
            if (tok_i == seg_i->tokens.end()) {
                ++seg_i;
                tok_i = seg_i->tokens.begin();
            }
        }
    }
]==] [==[            ++tok_i;
            if (tok_i == seg_i->tokens.end()) {
                ++seg_i;
                if (seg_i == state->result_all.end()) {
                    break; // AUREA-4: era o ultimo token
                }
                tok_i = seg_i->tokens.begin();
            }
        }
    }
]==])

# 4) "pthread_create failed: Try again": sem thread livre o std::thread lançava
#    com as outras ainda por juntar (std::terminate) e o ggml abortava. A parte
#    que não ganhou thread roda na própria thread que chama.
aurea_patch_source("${_wsp}" "AUREA-5:" [==[            workers[iw] = std::thread(
                    log_mel_spectrogram_worker_thread, iw + 1, hann, std::cref(samples_padded),
                    n_samples + stage_2_pad, frame_size, frame_step, n_threads,
                    std::cref(filters), std::ref(mel));
]==] [==[            try {
                workers[iw] = std::thread(
                    log_mel_spectrogram_worker_thread, iw + 1, hann, std::cref(samples_padded),
                    n_samples + stage_2_pad, frame_size, frame_step, n_threads,
                    std::cref(filters), std::ref(mel));
            } catch (const std::system_error &) { // AUREA-5: sem thread livre, faz aqui
                log_mel_spectrogram_worker_thread(iw + 1, hann, samples_padded, n_samples + stage_2_pad, frame_size, frame_step, n_threads, filters, mel);
            }
]==])
aurea_patch_source("${_wsp}" "workers[iw].joinable()" [==[            workers[iw].join();
]==] [==[            if (workers[iw].joinable()) workers[iw].join();
]==])
aurea_patch_source("${_wsp}" "AUREA-6:" [==[threads[t] = std::thread(process);]==]
    [==[try { threads[t] = std::thread(process); } catch (const std::system_error &) { break; } // AUREA-6: process() divide por contador]==])
aurea_patch_source("${_wsp}" "threads[t].joinable()" [==[threads[t].join();]==]
    [==[if (threads[t].joinable()) threads[t].join();]==])
aurea_patch_source("${_ggc}" "AUREA-7:" [==[        GGML_ASSERT(rc == 0);
]==] [==[        if (rc != 0) { // AUREA-7: sem thread livre, segue com as que existem
            threadpool->n_threads = j;
            break;
        }
]==])

# 5) Sem pool o backend de CPU criava e juntava n-1 threads a CADA grafo (um por
#    token decodificado). O backend cria o seu na primeira conta e solta no fim.
aurea_patch_source("${_ggx}" "AUREA-8:" [==[    uint8_t *           work_data;
    size_t              work_size;

    ggml_abort_callback abort_callback;
    void *              abort_callback_data;
};
]==] [==[    uint8_t *           work_data;
    size_t              work_size;

    ggml_abort_callback abort_callback;
    void *              abort_callback_data;

    ggml_threadpool_t   aurea_pool = NULL; // AUREA-8: reaproveitado entre os grafos
    int                 aurea_pool_threads = 0;
};
]==])
aurea_patch_source("${_ggx}" "ggml_threadpool_free(cpu_ctx->aurea_pool); // free" [==[    delete[] cpu_ctx->work_data;
    delete cpu_ctx;
    delete backend;
]==] [==[    ggml_threadpool_free(cpu_ctx->aurea_pool); // free
    delete[] cpu_ctx->work_data;
    delete cpu_ctx;
    delete backend;
]==])
aurea_patch_source("${_ggx}" "ggml_threadpool_free(cpu_ctx->aurea_pool); // resize" [==[    struct ggml_cplan cplan = ggml_graph_plan(cgraph, cpu_ctx->n_threads, cpu_ctx->threadpool);

    if (cpu_ctx->work_size < cplan.work_size) {]==] [==[    if (cpu_ctx->threadpool == NULL && cpu_ctx->n_threads > 1 && cpu_ctx->aurea_pool_threads != cpu_ctx->n_threads) {
        ggml_threadpool_free(cpu_ctx->aurea_pool); // resize
        struct ggml_threadpool_params aurea_params = ggml_threadpool_params_default(cpu_ctx->n_threads);
        cpu_ctx->aurea_pool = ggml_threadpool_new(&aurea_params);
        cpu_ctx->aurea_pool_threads = cpu_ctx->n_threads;
    }
    struct ggml_cplan cplan = ggml_graph_plan(cgraph, cpu_ctx->n_threads,
        cpu_ctx->threadpool ? cpu_ctx->threadpool : cpu_ctx->n_threads > 1 ? cpu_ctx->aurea_pool : NULL);

    if (cpu_ctx->work_size < cplan.work_size) {]==])
