// Included in Renderer.cpp: shared Vulkan/Metal/GLES implementation.
void Renderer::configure_scene_quality(const scene3d::SceneFrame& group) noexcept {
    HeavyQuality q = heavyQ_;
    apply_scene3d_quality(q, static_cast<Scene3DQuality>(group.post.quality));
    // 1.0.7.1: o export usa sombra 4096 e o MSAA pedido; depois de
    // reduce_export_scene_memory (sem memória mesmo em etapas), 2048 e até 2×.
    const bool fullShadow = heavyQ_.exportFrame ? !exportSceneMemoryReduced_ : !lowMemoryDevice_;
    scene3d_.set_shadow_map_cap(fullShadow ? 4096u : 2048u);
    scene3d_.set_quality(q.shadowMapSize, q.shadowFilter, heavyQ_.lodBias, !heavyQ_.exportFrame);
    const u32 msaa = heavyQ_.exportFrame && exportSceneMemoryReduced_ ? std::min<u32>(q.msaaSamples, 2u) : q.msaaSamples;
    scene3d_.set_post_quality(msaa, q.fxaa, q.bloomStartDiv, q.bloomLevels);
    scene3d_.set_ao_quality(q.aoDirections, q.aoSteps);
    scene3d_.set_screen_effect_quality(q.screenEffectDiv, q.reflectionSteps, q.volumetricSteps);
    // 1.2.0 F2: traçado de raios. Aparelho com pouca memória fica no Médio.
    // 1.2.6: o export sem memória também desce para o Médio (sonda de 128, ~1,5
    // MB). Antes ele desligava: o reflexo e a luz que a pessoa via na prévia
    // sumiam do vídeo sem aviso.
    const bool leanTracing = lowMemoryDevice_ || (heavyQ_.exportFrame && exportSceneMemoryReduced_);
    scene3d_.set_ray_tracing_cap(leanTracing ? 1u : 2u);
    scene3d_.set_dof_quality(heavyQ_.exportFrame ? 96u
        : static_cast<Scene3DQuality>(group.post.quality) == Scene3DQuality::Low ? 16u : 32u);
    const auto tier = static_cast<Scene3DQuality>(group.post.quality);
    auto preview = scene3d::EnvironmentQuality::preview();
    if (tier == Scene3DQuality::Low) preview = scene3d::EnvironmentQuality{128u, 256u, 2u};
    else if (tier == Scene3DQuality::Ultra) preview = scene3d::EnvironmentQuality::final_quality();
    scene3d_.set_environment_quality(preview, scene3d::EnvironmentQuality::final_quality());
    scene3d_.set_environment_wait(heavyQ_.exportFrame);
}

Status Renderer::render_bounded_scene_exposures(const FrameSnapshot& snap, const RenderSettings& settings,
    u32 width, u32 height, std::span<TextureHandle> textures,
    FrameStats& stats, RenderTimings& timings) noexcept {
    if (snap.sceneExposureBatches.empty()) return OkStatus;
    if (!settings.boundedSceneExposure || !settings.finalQuality || !snap.nested.empty())
        return Status{Errc::InvalidState, "plano de exposicao limitado incompativel"};
    if (textures.size() != snap.scenes.size())
        return Status{Errc::InvalidArgument, "resultados de exposicao 3D incompletos"};
    TextureDesc desc; desc.width = width; desc.height = height; desc.format = kWorkFormat;
    desc.sampled = true; desc.renderTarget = true; desc.transferSrc = true; desc.transferDst = true;
    const auto additive = shaders_.pipeline(PipelineKey::graphics(
        ShaderId::composite_layer_vert, ShaderId::composite_layer_frag, kWorkFormat, true, BlendMode::Add));
    if (!additive) return additive.status();
    const u64 sampler = shaders_.sampler(CommonSampler::LinearClamp).id;
    const f32 compW = static_cast<f32>(snap.compWidth), compH = static_cast<f32>(snap.compHeight);
    const auto cancelled = [&] { settings.beat(); return settings.cancelFlag && settings.cancelFlag->load(std::memory_order_acquire); };

    for (const auto& batch : snap.sceneExposureBatches) {
        if (!batch.samplesPerBatch || batch.scene >= snap.scenes.size())
            return Status{Errc::OutOfMemory, "uma amostra 3D excede o orcamento de exposicao"};
        const auto& group = snap.scenes[batch.scene];
        if (group.blurFrames.empty() || !group.planeLayers.empty() || !group.particleLayers.empty())
            return Status{Errc::InvalidState, "exposicao progressiva exige grupo 3D puro"};
        configure_scene_quality(group);
        scene3d_.finish_environment(group.environment);
        if (scene3d_.incomplete()) return Status{Errc::InvalidState, "ambiente 3D incompleto"};
        struct Accumulators {
            TransientTexturePool& pool;
            TextureHandle display{}, hdr{};
            u64 pendingFrame = 0;
            ~Accumulators() {
                for (const auto texture : {display, hdr}) if (texture.valid()) {
                    if (pendingFrame) pool.retire(texture, pendingFrame); else pool.release(texture);
                }
            }
        } held{pool_};
        const u32 count = static_cast<u32>(group.blurFrames.size());
        // 1.1.4 (1000 modelos 3D, Moto g52): com MSAA o passe PBR do Adreno 610
        // levava 1,3 s por amostra com 30 modelos (a tela em ~100 blocos de GMEM,
        // cada um refaz a geometria) e com 100 modelos passava do vigia do driver.
        // Com várias amostras de exposição a própria soma suaviza as bordas: cada
        // amostra sai SEM MSAA, deslocada uma fração de pixel (Halton 2,3), como
        // um buffer de acumulação. A partir de 8 amostras isso iguala ou passa o
        // MSAA 4x; menos que isso fica o MSAA de sempre. Só na cena PESADA
        // (triângulos acima de kSceneExposureJitterAaTriangles, ou amostra já
        // medida acima do orçamento): numa cena comum a borda de um objeto sem
        // desfoque fica idêntica à do quadro sem motion blur.
        u64 sceneTriangles = 0;
        for (const auto& inst : group.instances)
            if (inst.asset) sceneTriangles += inst.asset->stats.triangles;
        const bool heavyScene = sceneTriangles > kSceneExposureJitterAaTriangles
            || sceneExposureSampleNs_ > kSceneExposureSegmentSampleNs;
        const bool jitterAa = heavyScene && count >= kSceneExposureJitterAaSamples && scene3d_.antialias();
        struct SceneRestore {
            scene3d::SceneRenderer& scene; bool antialias;
            ~SceneRestore() { if (antialias) scene.set_antialias(true); scene.set_pass_triangle_split(0); }
        } sceneRestore{scene3d_, jitterAa};
        if (jitterAa) scene3d_.set_antialias(false);
        // Cena gigante: o passe PBR em partes (só sem MSAA); o envio em partes
        // abaixo manda cada passe numa submissão com cerca própria.
        scene3d_.set_pass_triangle_split(kSceneExposurePassTriangles);
        bool hdrUsed = false;
        // 1.1.4 (P0-3): o tamanho do lote vinha só da resolução. Um lote que
        // passa de kSlowSceneExposureBatchNs (Adreno 610: 4 cenas 3D com sombra
        // 4096 e MSAA) leva os próximos à metade, neste quadro e no resto do
        // export; as amostras e a soma são as mesmas.
        u32 perBatch = std::max(1u, batch.samplesPerBatch);
        if (sceneExposureBatchCap_) perBatch = std::min(perBatch, sceneExposureBatchCap_);
        // 1.1.4 (1000 modelos 3D, Moto g52): o 1o lote de 8 cenas inteiras passava do
        // vigia do driver (VK_ERROR_DEVICE_LOST) antes de qualquer redução agir. Sem
        // custo medido, o lote começa com UMA amostra; depois cresce pelo tempo medido
        // por amostra até caber em kSlowSceneExposureBatchNs.
        const u32 planned = perBatch;
        auto fitBatch = [&](u64 sampleNs) {
            return sampleNs ? static_cast<u32>(std::clamp<u64>(kSlowSceneExposureBatchNs / sampleNs, 1, planned)) : 1u;
        };
        perBatch = fitBatch(sceneExposureSampleNs_);
        u64 lastWaitNs = 0;
        // Diagnóstico: o 1o lote do export mede cada passe na GPU (o custo
        // de uma amostra é o que decide se ela cabe no vigia do driver).
        bool timeBatch = sceneExposureSampleNs_ == 0;
        for (u32 first = 0, stop = 0; first < count; first = stop) {
            if (cancelled()) return Errc::Cancelled;
            FrameBegin frame;
            if (auto status = backend_->begin_offscreen_frame(frame); !status.ok()) return status;
            // Mesmo motivo de render_staged_scene_targets: a textura trocada
            // sobe antes da primeira amostra do obturador.
            flush_uploads();
            const u64 started = monotonic_ns();
            lastWaitNs = 0;
            pool_.begin_frame(*backend_, frame.frameNumber);
            graph_.reset(); effectVideoImages_.clear(); arena_.reset();
            bool executed = false;
            u32 integrationDraws = 0;
            // Espera a cerca de um envio (o lote, ou uma parte dele).
            auto wait_fence = [&](u64 frameNumber) {
                const u64 waitStarted = monotonic_ns();
                Status waited;
                constexpr u64 hardCap = 120ull * 1000 * 1000 * 1000;
                const u64 limit = std::clamp<u64>(settings.sceneExposureFenceTimeoutNs, 1, hardCap);
                do {
                    if (cancelled()) { waited = Errc::Cancelled; break; }
                    const u64 elapsed = monotonic_ns() - waitStarted;
                    const u64 slice = std::min<u64>(100ull * 1000 * 1000, elapsed < limit ? limit - elapsed : 1);
                    waited = backend_->wait_frame(frameNumber, slice);
                    if (waited.code() != Errc::Timeout || monotonic_ns() - waitStarted >= limit) break;
                } while (true);
                lastWaitNs += monotonic_ns() - waitStarted;
                timings.sceneExposureWaitMs += static_cast<f32>((monotonic_ns() - waitStarted) * 1e-6);
                if (waited.ok() && settings.offscreenFenceCompleted)
                    settings.offscreenFenceCompleted(settings.offscreenFenceContext, frameNumber);
                return waited;
            };
            auto finish = [&](Status status) {
                graph_.release(pool_); pool_.end_frame();
                const auto submitted = backend_->end_frame();
                timings.sceneExposureRecordMs += static_cast<f32>((monotonic_ns() - started) * 1e-6);
                ++timings.sceneExposureBatches;
                if (executed) held.pendingFrame = frame.frameNumber;
                auto abandon = [&](Status failure) {
                    if (textures[batch.scene].valid()) {
                        pool_.retire(textures[batch.scene], frame.frameNumber); textures[batch.scene] = {};
                    }
                    return failure;
                };
                if (!submitted.ok()) {
                    // Device loss at submission must reach the recovery owner,
                    // even if an earlier recording/allocation also failed.
                    AUREA_LOG_ERROR("exposicao 3D: submissao falhou (%d), gravacao %d",
                        submitted.raw(), status.raw());
                    return abandon(submitted);
                }
                if (!status.ok()) return abandon(status);
                // No upload pool entry may return to the CPU before this fence.
                if (const Status waited = wait_fence(frame.frameNumber); !waited.ok()) return abandon(waited);
                held.pendingFrame = 0;
                return OkStatus;
            };
            if (!held.display.valid()) {
                const auto target = pool_.acquire_checked(desc);
                if (!target.ok()) return finish(target.status());
                held.display = *target;
            }
            const FGTexture display = graph_.import_texture("3d-exposicao-display", held.display, desc);
            FGTexture radiance;
            if (held.hdr.valid()) radiance = graph_.import_texture("3d-exposicao-linear", held.hdr, desc);
            stop = std::min(count, first + perBatch);
            auto integrate = [&](FGTexture destination, FGTexture source, LoadOp load, bool hdr) {
                const u32 pass = graph_.add_raster_pass("3d-desfoque", PassStage::Composite,
                    destination, load, Vec4{}, [source, pipeline = *additive, sampler, compW, compH, count, hdr](PassContext& pc) {
                        pc.cmds.bind_pipeline(pipeline);
                        pc.cmds.bind_texture(0, pc.texture(source), SamplerHandle{sampler});
                        LayerPush push; push.clipFromLayer = clip_from_comp(compW, compH);
                        push.region = Vec4{0, 0, compW, compH}; push.uvRect = Vec4{0, 0, 1, 1};
                        push.params = Vec4{1.f / count, 0, 0, hdr ? -1.f : 0.f};
                        pc.cmds.push_constants(&push, sizeof(push)); pc.cmds.draw(6);
                    });
                graph_.read(pass, source); graph_.mark_side_effect(pass);
                if (pass != kInvalidIndex) ++integrationDraws;
                return pass != kInvalidIndex;
            };
            scene3d::SceneRenderer::ExposureShadow exposureShadow;
            for (u32 sample = first; sample < stop; ++sample) {
                if (cancelled()) return finish(Errc::Cancelled);
                FGTexture color, hdr;
                const Vec2 jitter = jitterAa ? Vec2{scene_exposure_jitter(sample, 2), scene_exposure_jitter(sample, 3)} : Vec2{};
                if (!scene3d_.build(graph_, arena_, group.blurFrames[sample], width, height,
                        frame.frameNumber, color, nullptr, nullptr, 0, nullptr, &hdr, jitter, &exposureShadow))
                    return finish(Status{Errc::InvalidState, "amostra de exposicao 3D incompleta"});
                if (!integrate(display, color, sample == 0 ? LoadOp::Clear : LoadOp::Load, false))
                    return finish(Status{Errc::OutOfMemory, "passe de exposicao 3D"});
                if (hdr.valid()) {
                    if (!radiance.valid()) {
                        const auto target = pool_.acquire_checked(desc);
                        if (!target.ok()) return finish(target.status());
                        held.hdr = *target;
                        radiance = graph_.import_texture("3d-exposicao-linear", held.hdr, desc);
                    }
                    if (!integrate(radiance, hdr, hdrUsed ? LoadOp::Load : LoadOp::Clear, true))
                        return finish(Status{Errc::OutOfMemory, "passe HDR de exposicao 3D"});
                    hdrUsed = true;
                }
            }
            FGTexture output = display;
            if (stop == count) {
                FGTexture encoded;
                if (hdrUsed) {
                    encoded = graph_.create_texture("3d-exposicao-resolve", desc);
                    const u32 pass = graph_.add_raster_pass("3d-exposicao-resolve", PassStage::Composite,
                        encoded, LoadOp::Clear, Vec4{}, [radiance, pipeline = *additive, sampler, compW, compH](PassContext& pc) {
                            pc.cmds.bind_pipeline(pipeline);
                            pc.cmds.bind_texture(0, pc.texture(radiance), SamplerHandle{sampler});
                            LayerPush push; push.clipFromLayer = clip_from_comp(compW, compH);
                            push.region = Vec4{0, 0, compW, compH}; push.uvRect = Vec4{0, 0, 1, 1};
                            push.params = Vec4{1, 0, 0, -2};
                            pc.cmds.push_constants(&push, sizeof(push)); pc.cmds.draw(6);
                        });
                    if (pass == kInvalidIndex) return finish(Status{Errc::OutOfMemory, "resolve HDR 3D"});
                    graph_.read(pass, radiance);
                    ++integrationDraws;
                }
                output = scene3d_.finish_exposure(graph_, group, width, height, display, encoded);
                if (!output.valid()) return finish(Status{Errc::InvalidState, "pos-processo de exposicao 3D"});
            }
            graph_.set_output(output, ResourceState::ShaderRead);
            // 1.1.4: amostra que sozinha passa do orçamento (passe PBR dividido,
            // ou medida acima de kSceneExposureSegmentSampleNs) vai em partes:
            // um passe por envio, cada um esperando a cerca do anterior — o vigia
            // do driver conta cada envio, não a amostra inteira.
            const bool segmented = scene3d_.stats().pbrPassParts > 0
                || sceneExposureSampleNs_ > kSceneExposureSegmentSampleNs;
            Status status = OkStatus;
            if (!segmented) {
                status = graph_.compile(pool_);
                if (status.ok() && cancelled()) status = Errc::Cancelled;
                if (status.ok() && !frame.commands) status = Errc::InvalidState;
                if (status.ok()) {
                    graph_.execute(*frame.commands, settings.gpuTimers || timeBatch);
                    executed = true;
                }
            } else {
                timeBatch = false;
                status = graph_.prepare_segments();
                const u32 steps = status.ok() ? static_cast<u32>(graph_.order().size()) : 0u;
                for (u32 step = 0; status.ok() && step < steps; ++step) {
                    if (cancelled()) { status = Errc::Cancelled; break; }
                    if (step > 0) {
                        const Status sent = backend_->end_frame();
                        if (!sent.ok()) {
                            AUREA_LOG_ERROR("exposicao 3D: envio da parte %u/%u falhou (%d)", step, steps, sent.raw());
                            graph_.release(pool_); pool_.end_frame();
                            return sent;
                        }
                        held.pendingFrame = frame.frameNumber;
                        if (const Status done = wait_fence(frame.frameNumber); !done.ok()) {
                            graph_.release(pool_); pool_.end_frame();
                            return done;
                        }
                        held.pendingFrame = 0;
                        ++timings.sceneExposureBatches;
                        graph_.release_completed_segment(pool_);
                        pool_.end_frame();
                        FrameBegin next;
                        if (const Status begun = backend_->begin_offscreen_frame(next); !begun.ok()) {
                            graph_.release(pool_);
                            return begun;
                        }
                        frame = next;
                        pool_.begin_frame(*backend_, frame.frameNumber);
                    }
                    status = graph_.compile_segment(pool_, step, 1);
                    if (status.ok() && !frame.commands) status = Errc::InvalidState;
                    if (status.ok()) { graph_.execute(*frame.commands, false); executed = true; }
                }
            }
            if (status.ok() && executed) {
                if (stop == count && output != display) {
                    textures[batch.scene] = graph_.take_output(output);
                    if (!textures[batch.scene].valid())
                        status = Status{Errc::InvalidState, "exposicao 3D sem textura resolvida"};
                }
                stats.passesExecuted += graph_.stats().passesExecuted;
                stats.passesCulled += graph_.stats().passesCulled;
            }
            const auto& st = scene3d_.stats();
            // SceneRenderer accumulates all builds with the same frame number.
            // Transfer/compute passes are reported as passes, never as draws.
            stats.drawCalls += st.drawCalls + st.shadowDrawCalls + integrationDraws;
            heavyStats_.lastSceneDrawCalls += st.drawCalls;
            heavyStats_.lastSceneShadowDrawCalls += st.shadowDrawCalls;
            heavyStats_.lastSceneInstancedDraws += st.instancedDraws;
            heavyStats_.lastSceneVisible += st.visiblePrimitives;
            heavyStats_.lastSceneCulled += st.culledPrimitives;
            heavyStats_.lastSceneTriangles += st.triangles;
            heavyStats_.lastShadowMapSize = std::max(heavyStats_.lastShadowMapSize, st.shadowMapSize);
            if (scene3d_.incomplete() && status.ok()) status = Status{Errc::InvalidState, "exposicao 3D incompleta"};
            if (auto done = finish(status); !done.ok()) return done;
            if (timeBatch) {
                timeBatch = false;
                f32 total = 0.0f;
                backend_->wait_idle();   // o quadro já terminou: só colhe os timestamps
                GpuTiming passes[96];
                const u32 n = backend_->read_gpu_timings(passes, 96, &total);
                std::sort(passes, passes + n, [](const GpuTiming& a, const GpuTiming& b) { return a.ms > b.ms; });
                char line[512]; int used = 0;
                for (u32 i = 0; i < n && i < 10 && used >= 0 && used < static_cast<int>(sizeof(line)); ++i)
                    used += std::snprintf(line + used, sizeof(line) - static_cast<usize>(used), " %s=%.1f",
                                          passes[i].label ? passes[i].label : "?", static_cast<f64>(passes[i].ms));
                AUREA_LOG_INFO("exposicao 3D: GPU do 1o lote %.1f ms em %u passes:%s", static_cast<f64>(total), n, n ? line : "");
            }
            // O 1o lote do renderizador também compila pipelines e cria a sombra: não conta.
            // O custo por amostra mede o lote inteiro (gravação + GPU). O 1o lote do
            // renderizador também compila pipelines: superestima, o que só deixa o
            // próximo lote menor (seguro); os seguintes corrigem.
            if (const u64 batchNs = monotonic_ns() - started; stop > first) {
                const u64 sampleNs = std::max<u64>(1, batchNs / (stop - first));
                const bool known = sceneExposureSampleNs_ != 0;
                sceneExposureSampleNs_ = sampleNs;
                const u32 next = fitBatch(sampleNs);
                if (next < perBatch || !known) {
                    const auto& sst = scene3d_.stats();
                    AUREA_LOG_INFO("exposicao 3D: lote de %u amostra(s) levou %.0f ms (espera GPU %.0f ms); "
                                   "desenhos %u, sombra %u (%u px), triangulos %u, visiveis %u, velocidade %u, "
                                   "ao %d fog %d ssr %d; %u por envio daqui em diante",
                                   stop - first, static_cast<f64>(batchNs) / 1e6, static_cast<f64>(lastWaitNs) / 1e6,
                                   sst.drawCalls, sst.shadowDrawCalls, sst.shadowMapSize, sst.triangles,
                                   sst.visiblePrimitives, sst.velocityDraws, sst.ambientOcclusion ? 1 : 0,
                                   sst.volumetricFog ? 1 : 0, sst.screenReflections ? 1 : 0, next);
                }
                if (known && next < planned) sceneExposureBatchCap_ = sceneExposureBatchCap_ ? std::min(sceneExposureBatchCap_, next) : next;
                perBatch = next;
            }
            // With no post output the accumulator itself is the result. Its
            // submitted frame has completed, so the compositor can own it.
            if (stop == count && output == display) {
                textures[batch.scene] = held.display;
                held.display = {};
            }
        }
    }
    return OkStatus;
}
