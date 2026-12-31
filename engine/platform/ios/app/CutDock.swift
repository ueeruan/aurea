// =============================================================================
//  Aurea / platform / ios / app / CutDock.swift
//
//  AUREACUT · a barra de ferramentas. Sem nada escolhido ela cria; com um clipe
//  escolhido ela mostra só o que serve para aquele tipo de clipe.
//  Par do cut/CutDock.kt.
// =============================================================================
import SwiftUI
import UIKit

private struct CutTool: Identifiable {
    let icon: CutIcon
    let label: String
    let tag: String
    var on = false
    var enabled = true
    let run: () -> Void
    var id: String { tag }
}

/// Largura do botão: 66, ou o que a palavra mais comprida do rótulo pedir.
@MainActor private enum CutToolWidth {
    private static var known: [String: CGFloat] = [:]

    static func of(_ label: String) -> CGFloat {
        if let width = known[label] { return width }
        let font: UIFont = UIFont(name: AppUiFont.applied ?? "Roboto-Regular", size: 10.5) ?? UIFont.systemFont(ofSize: 10.5)
        var word: CGFloat = 0
        for part in label.split(separator: " ") {
            word = max(word, (String(part) as NSString).size(withAttributes: [.font: font]).width)
        }
        let width: CGFloat = max(66, word.rounded(.up) + 4)
        known[label] = width
        return width
    }
}

private struct CutDockOffset: PreferenceKey {
    static let defaultValue: CGFloat = 0
    static func reduce(value: inout CGFloat, nextValue: () -> CGFloat) { value += nextValue() }
}

@MainActor struct CutDock: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var state: CutState
    let board: CutBoard
    /// Só guarda a rolagem depois de voltar para a que estava guardada.
    @State private var restored = false

    var body: some View {
        let clip: CutClip? = board.find(model.primarySelection)
        let tools: [CutTool] = clip.map { CutTools.clip(model, state, $0) } ?? CutTools.root(model, state, board)
        HStack(spacing: 0) {
            if clip != nil { back }
            ScrollViewReader { proxy in
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 0) {
                        ForEach(tools) { tool in CutToolButton(tool: tool).id(tool.tag) }
                    }
                    .padding(.horizontal, 4)
                    .background(GeometryReader { g in
                        Color.clear.preference(key: CutDockOffset.self, value: g.frame(in: .named("cut.dock.scroll")).minX)
                    })
                }
                .coordinateSpace(name: "cut.dock.scroll")
                .onPreferenceChange(CutDockOffset.self) { x in DispatchQueue.main.async { remember(-x, tools) } }
                .onAppear { restore(proxy, clip?.id) }
                .onChange(of: clip?.id) { id in restart(proxy, id, tools.first?.tag) }
            }
        }
        .frame(height: 64)
        .background(AureaColors.editorPanel)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("cut.dock")
    }

    private var back: some View {
        CutIconButton(icon: .back, label: AureaText.t("ac_back"), tag: "cut.dock.back", size: 32, glyph: 18) { model.clearSelection() }
            .frame(width: 32, height: 50)
            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 9))
            .padding(.leading, 6)
    }

    /// Fechar um painel volta à ferramenta de onde ele saiu.
    private func restore(_ proxy: ScrollViewProxy, _ id: Int64?) {
        if state.dockOf != id {
            state.dockOf = id
            state.dock = nil
        }
        let saved: String? = state.dock
        DispatchQueue.main.async {
            if let saved { proxy.scrollTo(saved, anchor: .leading) }
            restored = true
        }
    }

    /// Outro clipe recomeça a barra.
    private func restart(_ proxy: ScrollViewProxy, _ id: Int64?, _ first: String?) {
        guard state.dockOf != id else { return }
        state.dockOf = id
        state.dock = nil
        if let first { DispatchQueue.main.async { proxy.scrollTo(first, anchor: .leading) } }
    }

    private func remember(_ offset: CGFloat, _ tools: [CutTool]) {
        guard restored else { return }
        var x: CGFloat = 4
        for tool in tools {
            let width = CutToolWidth.of(tool.label)
            if offset < x + width / 2 { state.dock = tool.tag; return }
            x += width
        }
    }
}

@MainActor private struct CutToolButton: View {
    let tool: CutTool
    var body: some View {
        let ink: Color = !tool.enabled ? AureaColors.disabled : (tool.on ? AureaColors.accent : AureaColors.text)
        Button(action: tool.run) {
            VStack(spacing: 4) {
                CutGlyph(icon: tool.icon, color: ink, size: 23)
                Text(tool.label).font(.aurea(size: 10.5)).foregroundStyle(ink)
                    .lineLimit(2).multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(width: CutToolWidth.of(tool.label), height: 64)
            .contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(!tool.enabled)
        .accessibilityLabel(tool.label)
        .accessibilityAddTraits(tool.on ? [.isSelected] : [])
        .accessibilityIdentifier("cut.tool.\(tool.tag)")
    }
}

/// Põe (ou acha) o efeito `key` no clipe escolhido e abre os controles dele. `idle` = sair sem mexer tira o que foi posto agora.
@MainActor private func openNamedEffect(_ model: AureaModel, _ state: CutState, _ key: String, title: String, idle: Bool = false) {
    guard let id = model.primarySelection else { return }
    let type = fxEffectTypeId(key)
    model.pause()
    let had = model.effects.contains { $0.typeId == type }
    if !had { model.addCatalogEffect(type, layers: [id]) }
    guard let effect = model.effects.last(where: { $0.typeId == type }) else { return }
    let mark: Int64 = !had && idle ? model.cutMark() : -1
    state.open(.effectControls(effectId: Int(effect.effectId), title: AureaText.t(title), idle: mark))
}

@MainActor private enum CutTools {
    static func root(_ model: AureaModel, _ state: CutState, _ board: CutBoard) -> [CutTool] {
        func panel(_ icon: CutIcon, _ label: String, _ tag: String, _ next: CutPanel) -> CutTool {
            CutTool(icon: icon, label: AureaText.t(label), tag: tag) {
                model.pause()
                state.open(next)
            }
        }
        let under: CutClip? = board.mainAt(Int(model.status.playhead))
        let edit = CutTool(icon: .scissors, label: AureaText.t("ac_tool_edit"), tag: "edit", enabled: under != nil) {
            guard let under else { return }
            if !under.has(Int(model.status.playhead)) { model.seek(toFrame: Int64(under.end - 1)) }
            model.select(layerId: under.id, openOptions: false)
        }
        let text = CutTool(icon: .text, label: AureaText.t("ac_tool_text"), tag: "text") { cutNewText(model, state) }
        return [
            edit,
            panel(.music, "ac_tool_audio", "audio", .audio),
            text,
            panel(.sticker, "ac_tool_stickers", "stickers", .stickers),
            panel(.overlay, "ac_tool_overlay", "overlay", .media(overlay: true)),
            panel(.effects, "ac_tool_effects", "effects", .effects(clip: false)),
            panel(.captions, "ac_tool_captions", "captions", .captions),
            panel(.filter, "ac_tool_filters", "filters", .filters(clip: false)),
            panel(.adjust, "ac_tool_adjust", "adjust", .adjust(clip: false)),
            panel(.ratio, "ac_tool_ratio", "ratio", .ratio),
            panel(.background, "ac_tool_background", "background", .background),
        ]
    }

    static func clip(_ model: AureaModel, _ state: CutState, _ clip: CutClip) -> [CutTool] {
        let id = clip.id
        let row: LayerItem? = clip.row
        let at = Int(model.status.playhead)
        let lane = CutModel.kindOf(clip)
        let video = clip.kind == 1
        let image = clip.kind == 2
        let sound = clip.kind == 3
        let text = clip.kind == 4
        let shape = clip.kind == 5
        let picture = video || image || clip.kind == 12
        let special = !picture && !sound && !text && !shape && !clip.adjustment
        let heard = row?.hasSound == true
        let free = row?.locked != true
        let flags: UInt32 = CutDetail.bits(model, "timeFlags")
        let hidden = row?.visible == false
        var out: [CutTool] = []

        func tool(_ icon: CutIcon, _ label: String, _ tag: String, on: Bool = false, enabled: Bool = true, _ run: @escaping () -> Void) {
            out.append(CutTool(icon: icon, label: AureaText.t(label), tag: tag, on: on, enabled: enabled && free, run: run))
        }
        func panel(_ icon: CutIcon, _ label: String, _ tag: String, _ next: CutPanel, on: Bool = false) {
            tool(icon, label, tag, on: on) {
                model.pause()
                state.open(next)
            }
        }

        if text { panel(.edit, "ac_tool_edit_text", "editText", .text(tab: 0)) }
        if text { panel(.style, "ac_tool_style", "style", .text(tab: 2)) }
        tool(.scissors, "ac_tool_split", "split", enabled: at > clip.start && at < clip.end) { model.splitAtPlayhead([id]) }
        if video || sound { panel(.speed, "ac_tool_speed", "speed", .speed) }
        if heard || sound { panel(.volume, "ac_tool_volume", "volume", .volume) }
        if picture || shape { panel(.animation, "ac_tool_animation", "animation", .animation) }
        if text { panel(.animation, "ac_tool_animation", "animation", .text(tab: 3)) }
        tool(.trash, "ac_tool_delete", "delete") { model.cutDelete(id, ripple: clip.main) }
        if shape { panel(.style, "ac_tool_color", "color", .shapeColor) }
        if !sound {
            // O efeito de cor é de Filtros e Ajustar: não acende Efeitos.
            let grade = fxEffectTypeId("aurea.color.grade")
            let lit = model.effects.contains { !$0.isDecoration && $0.typeId != grade }
            panel(.effects, "ac_tool_effects", "effects", .effects(clip: true), on: lit)
        }
        if picture || clip.adjustment {
            panel(.filter, "ac_tool_filters", "filters", .filters(clip: true), on: gradeOf(model, role: CutGradeRole.filter) != nil)
            panel(.adjust, "ac_tool_adjust", "adjust", .adjust(clip: true), on: gradeOf(model, role: CutGradeRole.adjust) != nil)
        }
        if video || image {
            tool(.cutout, "ac_tool_cutout", "cutout") {
                guard let effect = model.cutRemoveBackground(id) else { return }
                state.open(.effectControls(effectId: effect, title: AureaText.t("ac_tool_cutout")))
            }
        }
        if picture {
            panel(.mask, "ac_tool_mask", "mask", .mask, on: (row?.maskCount ?? 0) > 0)
            tool(.crop, "ac_tool_crop", "crop") { openNamedEffect(model, state, "aurea.transform.crop", title: "ac_tool_crop", idle: true) }
            tool(.chroma, "ac_tool_chroma", "chroma") { openNamedEffect(model, state, "aurea.key.chroma", title: "ac_tool_chroma") }
        }
        if !sound && !clip.adjustment {
            panel(.move, "ac_tool_transform", "transform", .transform)
            panel(.opacity, "ac_tool_blend", "blend", .blend)
        }
        if sound || heard {
            panel(.voice, "ac_tool_sound_effects", "soundEffects", .effects(clip: true, sound: true))
            tool(.beats, "ac_tool_beats", "beats", enabled: !model.importingMedia) { model.detectBeats(for: row) }
        }
        if picture && clip.main { tool(.toOverlay, "ac_tool_to_overlay", "toOverlay") { model.cutToOverlay(id) } }
        if lane == .overlay { tool(.toMain, "ac_tool_to_main", "toMain") { model.cutToMain(id) } }
        if video || image { panel(.replace, "ac_tool_replace", "replace", .media(overlay: false, replace: id)) }
        tool(.copy, "ac_tool_duplicate", "duplicate") { model.cutDuplicate(id) }
        if video {
            let reversed = flags & 1 != 0
            tool(.freeze, "ac_tool_freeze", "freeze", enabled: clip.has(at)) { model.cutFreeze(id) }
            tool(.reverse, "ac_tool_reverse", "reverse", on: reversed) { model.cutReverse(id, !reversed) }
        }
        if video && heard { tool(.detach, "ac_tool_extract", "extract") { model.cutExtractAudio(id) } }
        if text { panel(.captions, "ac_tool_captions", "captions", .captions) }
        if !sound && !clip.adjustment {
            let blurred = flags & 2 != 0
            tool(.blur, "ac_tool_motion_blur", "motionBlur", on: blurred) {
                if !blurred && !model.compMotionBlur { model.setCompositionMotionBlur(true) }
                model.setLayerMotionBlur(id, on: !blurred)
            }
        }
        if !clip.main && !sound {
            tool(.link, "ac_tool_follow", "follow", on: model.cutFollow) { model.changeCutFollow(!model.cutFollow) }
        }
        if !sound {
            tool(hidden ? .eyeOff : .eye, hidden ? "ac_tool_show" : "ac_tool_hide", "visible") {
                model.mutate { $0.setLayer(id, visible: hidden) }
                model.refreshModel(force: true)
            }
        }
        // Câmera, luz, 3D e partículas têm ferramentas próprias na Composição.
        if special { tool(.diamond3D, "ac_tool_composition", "composition") { model.setUiMode(AureaUiMode.composition) } }
        if free { return out }
        let unlock = CutTool(icon: .settings, label: AureaText.t("ac_tool_unlock"), tag: "unlock") {
            model.mutate { $0.setLayer(id, locked: false) }
            model.refreshModel(force: true)
        }
        return [unlock] + out
    }
}
