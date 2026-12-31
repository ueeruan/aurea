// =============================================================================
//  Aurea / platform / ios / app / CutStore.swift
//
//  AUREACUT · a trilha principal e as faixas. As regras são do motor
//  (EngineCut.cpp); aqui só a ordem das chamadas e o passo de desfazer.
//  Par do bloco AUREACUT do EditorStore.kt.
// =============================================================================
import Foundation
import SwiftUI

@MainActor extension AureaModel {
    private static let cutFollowKey = "aureacut.follow"

    func loadCutPreferences() {
        cutFollow = UserDefaults.standard.object(forKey: Self.cutFollowKey) as? Bool ?? true
        engine.setCutFollow(cutFollow)
    }

    func changeCutFollow(_ on: Bool) {
        cutFollow = on
        UserDefaults.standard.set(on, forKey: Self.cutFollowKey)
        engine.setCutFollow(on)
        toast = AureaText.t(on ? "ac_follow_on" : "ac_follow_off")
    }

    /// A marca de agora na pilha de desfazer; `cutMerge` junta tudo desde ela num passo só.
    func cutMark() -> Int64 { started ? engine.mergeUndo(-1) : 0 }
    func cutMerge(_ mark: Int64) { if started { _ = engine.mergeUndo(mark) } }

    /// Um elemento novo do AUREACUT (texto, figurinha, efeito, som): `make` cria, o motor
    /// põe na faixa certa a partir do cabeçote. Um passo de desfazer para tudo.
    @discardableResult
    func cutCreate(length: Int = 0, _ make: () -> Int64) -> Int64 {
        guard started else { return -1 }
        if status.playing != 0 { pause() }
        let at: Int64 = status.playhead
        let mark = cutMark()
        let id = make()
        guard id >= 0 else { return id }
        _ = engine.cutPlace(id, start: at, length: Int64(length), laneOf: 0, restack: true)
        cutMerge(mark)
        refreshModel(force: true)
        select(layerId: id, openOptions: false)
        return id
    }

    /// O som que acabou de entrar vai para uma faixa livre no quadro em que nasceu.
    /// A música para no fim do vídeo; `whole` (narração, som extraído) entra inteira.
    func landCutSound(_ id: Int64, _ mark: Int64, whole: Bool = false) {
        guard uiMode == AureaUiMode.cut else { return }
        _ = engine.cutPlace(id, start: -1, length: whole ? -1 : 0, laneOf: 0, restack: true)
        cutMerge(mark)
    }

    func landCutImports(_ ids: [Int64], audio: Set<Int64>, overlay: Bool, at: Int64, mark: Int64) {
        let media: [Int64] = ids.filter { !audio.contains($0) }
        if overlay {
            for id in media { _ = engine.cutPlace(id, start: at, length: 0, laneOf: 0, restack: true) }
        } else if !media.isEmpty {
            _ = engine.cutInsertMain(media.map { NSNumber(value: $0) }, frame: at)
        }
        for id in ids where audio.contains(id) { _ = engine.cutPlace(id, start: at, length: 0, laneOf: 0, restack: true) }
        cutMerge(mark)
    }

    /// Fotos e vídeos: na trilha principal, na ordem escolhida, ou por cima (`overlay`).
    func cutImport(_ items: [(URL, Bool)], overlay: Bool) {
        guard !items.isEmpty, !importingMedia else { return }
        pendingOverlayImport = overlay
        importMediaBatch(items)
    }

    /// Um som: o que já está em Media/ entra direto; o de fora é copiado antes.
    func cutImportAudio(_ url: URL, name: String? = nil) {
        let media = AureaPaths.media.standardizedFileURL.path + "/"
        if url.standardizedFileURL.path.hasPrefix(media) {
            importAudioSource(url, name: name ?? url.deletingPathExtension().lastPathComponent)
        } else {
            importMedia(url: url, kind: .audio)
        }
    }

    /// Move, estica ou troca de faixa; `laneOf` 0 = a própria (ou a primeira livre), −1 = faixa nova.
    @discardableResult
    func cutPlace(_ layer: Int64, start: Int, length: Int = 0, laneOf: Int64 = 0) -> Bool {
        let ok = engine.cutPlace(layer, start: Int64(start), length: Int64(length), laneOf: laneOf, restack: false)
        refreshModel(force: true)
        return ok
    }

    /// Entra na trilha principal, na emenda mais perto de `at` (sem ele, de onde o clipe está).
    @discardableResult
    func cutToMain(_ layer: Int64, at: Int? = nil) -> Bool {
        if status.playing != 0 { pause() }
        let own: Int? = layers.first { $0.id == layer }.map { Int($0.startFrame) }
        guard let from = at ?? own else { return false }
        let ok = engine.cutInsertMain([NSNumber(value: layer)], frame: Int64(from))
        refreshModel(force: true)
        return ok
    }

    /// Sobe para uma camada; `at` −1 = no mesmo tempo.
    @discardableResult
    func cutToOverlay(_ layer: Int64, at: Int = -1) -> Bool {
        if status.playing != 0 { pause() }
        let ok = engine.cutToOverlay(layer, atFrame: Int64(at))
        refreshModel(force: true)
        return ok
    }

    func cutDuplicate(_ layer: Int64) {
        if status.playing != 0 { pause() }
        let copy: Int64 = engine.cutDuplicate(layer)
        refreshModel(force: true)
        if copy > 0 { select(layerId: copy, openOptions: false) }
    }

    /// O próprio clipe, ampliado até cobrir a tela e desfocado, atrás do vídeo.
    @discardableResult
    func cutBlurBackground(_ layer: Int64, name: String) -> Bool {
        guard started else { return false }
        if status.playing != 0 { pause() }
        let mark = cutMark()
        let copy: Int64 = engine.cutBackdrop(layer)
        guard copy > 0 else { return false }
        refreshModel(force: true)
        select(layerId: copy, openOptions: false)
        guard let d = engine.layerDetail(copy) else { cutMerge(mark); return false }
        let w: Float = max(1, StageGeom.width(d))
        let h: Float = max(1, StageGeom.height(d))
        let fill: Float = max(Float(compositionWidth) / w, Float(compositionHeight) / h)
        let cover: Float = fill * 1.06
        mutate { _ = $0.resetLayerPosition(copy) }
        setTransform(8, value: 0, layer: copy)
        setTransform2(3, cover, 4, cover, layer: copy)
        mutate { $0.setLayer(copy, name: name) }
        let blur = fxEffectTypeId("aurea.blur.gaussian")
        addCatalogEffect(blur, layers: [copy])
        if let effect = effects.last(where: { $0.typeId == blur }) {
            let radius: Float = max(w, h) * 0.05
            mutate { core in
                core.setEffect(effect.effectId, forLayer: copy, paramIndex: 0, value: radius)
                core.setEffect(effect.effectId, forLayer: copy, paramIndex: 2, value: 1)
            }
        }
        cutMerge(mark)
        refreshModel(force: true)
        return true
    }

    /// Velocidade constante: na trilha principal o clipe encolhe ou cresce e os vizinhos acompanham.
    func cutSpeed(_ layer: Int64, from: Float, length: Int, speed: Float) {
        guard let row = layers.first(where: { $0.id == layer }) else { return }
        let rate: Float = min(max(speed, 0.1), 16)
        let frames = max(1, Int((Float(length) * from / rate).rounded()))
        guard frames != Int(row.endFrame - row.startFrame) else { return }
        let start = Int64(row.startFrame)
        if stretchLayerSpan(layer, start: start, end: start + Int64(frames)) { unaliasThumbs(layer) }
        refreshModel(force: true)
    }

    /// Camada de efeito vazia (o painel do AUREACUT põe o efeito nela).
    func cutAddAdjustment(name: String) -> Int64 {
        guard started else { return -1 }
        engine.run { $0.beginUndoGroup() }
        let id = Int64(engine.addNull(false))
        if id >= 0 {
            engine.setLayer(id, adjustment: true)
            engine.setLayer(id, name: name)
        }
        engine.run { $0.endUndoGroup() }
        guard id >= 0 else { toast = AureaText.t("msg_nao_foi_possivel_criar_a_camada_2", -id); return id }
        refreshModel(force: true)
        select(layerId: id, openOptions: false)
        return id
    }

    /// Sai da edição da máscara sem fechar mais nada.
    func cutEndMaskEdit() {
        selectedMask = nil
        selectedMaskPoint = nil
        maskDrawing = false
    }

    // --- Ações da barra -----------------------------------------------------------
    /// Na trilha principal o vão fecha (`ripple`); por cima o resto fica onde está.
    func cutDelete(_ layer: Int64, ripple: Bool) {
        guard layers.first(where: { $0.id == layer })?.locked != true else {
            toast = AureaText.t("editor_camada_bloqueada_desbloqueie_editar"); return
        }
        if status.playing != 0 { pause() }
        let ids = [NSNumber(value: layer)]
        if ripple { engine.rippleDeleteLayers(ids) } else { engine.deleteLayers(ids) }
        clearSelection()
        refreshModel(force: true)
    }

    /// "Extrair o áudio": o som vira camada própria e o vídeo fica mudo (um passo de desfazer).
    func cutExtractAudio(_ layer: Int64) {
        let mark = cutMark()
        let created = Int64(engine.extractAudio(fromLayer: layer))
        guard created >= 0 else { toast = AureaText.t("msg_este_video_nao_tem_som_para"); return }
        landCutSound(created, mark, whole: true)
        refreshModel(force: true)
        select(layerId: created, openOptions: false)
        toast = AureaText.t("msg_audio_extraido_o_video_ficou_mudo")
    }

    func cutFreeze(_ layer: Int64) {
        pause()
        let hold = Int32(max(1, compositionFps * 3))
        let created = Int64(engine.freezeFrame(forLayer: layer, frame: Int32(clamping: status.playhead), hold: hold))
        guard created >= 0 else { toast = AureaText.t("msg_posicione_o_cabecote_sobre_o_video"); return }
        refreshModel(force: true)
        select(layerId: created, openOptions: false)
        toast = AureaText.t("msg_quadro_congelado_por_3_s")
    }

    func cutReverse(_ layer: Int64, _ on: Bool) {
        mutate { $0.setLayer(layer, reversed: on) }
        unaliasThumbs(layer)
        refreshModel(force: true)
    }

    func cutMute(_ ids: [Int64], _ on: Bool) {
        mutate { core in for id in ids { core.setLayer(id, audioMuted: on) } }
        refreshModel(force: true)
    }

    /// Tira o fundo e devolve o efeito para o painel abrir; nil = não deu.
    func cutRemoveBackground(_ layer: Int64) -> Int? {
        if status.playing != 0 { pause() }
        if primarySelection != layer { select(layerId: layer, openOptions: false) }
        let effect = engine.bgRemoveApply(layer: layer)
        guard effect >= 0 else { toast = AureaText.t("bg_remove_failed"); return nil }
        refreshModel(force: true)
        return Int(effect)
    }
}
