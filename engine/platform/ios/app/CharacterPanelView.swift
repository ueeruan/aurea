import PhotosUI
import SwiftUI

// =============================================================================
// AUREA LIVE2D: um toque transforma a imagem num personagem (rosto achado,
// partes separadas, piscando e respirando) e daí tudo é direto: tocar na
// parte do corpo e arrastar, tocar numa pose ou num movimento pronto ou copiar o
// rosto de um vídeo. As regras moram no motor (EngineCharacter.cpp); gêmeo
// Android: CharacterPanel.kt e CharacterState.kt.
// =============================================================================

/// Os controles do personagem: a mesma ordem de `face_rig::Param` no motor.
enum CharacterParam {
    static let turn = 0, nod = 1, tilt = 2, eyeLeft = 3, eyeRight = 4, mouth = 5, smile = 6, browLeft = 7, browRight = 8
    static let sway = 9, breath = 10, breathRate = 11, hair = 23, gazeX = 25, gazeY = 26, blink = 27, idle = 28
    // Braços e pernas; esquerda = lado esquerdo da imagem, direita = o seguinte.
    static let armLift = 29, elbow = 31, hand = 33, legLift = 35, knee = 37, foot = 39, limbsFound = 59
    /// Cabelo puxado pela mão; com keyframes, fica onde a pessoa deixou.
    static let hairPullX = 60, hairPullY = 61
    /// −1 redonda ("o") .. 1 esticada ("i"); só no personagem separado.
    static let mouthForm = 62
    static let count = 63
    /// O que "Gravar pose" grava (Engine::character_pose_key).
    static let pose = [turn, nod, tilt, eyeLeft, eyeRight, mouth, smile, browLeft, browRight, sway, gazeX, gazeY] + Array(29..<41) + [60, 61, 62]
}

private typealias P = CharacterParam

/// Uma leitura de `Engine::query_character` (4 de cabeçalho + valores + keyframes).
struct CharacterInfo {
    private static let header = 4
    private let v: [Float]
    init?(_ raw: [NSNumber]) {
        guard raw.count >= Self.header + 2 * CharacterParam.count else { return nil }
        v = raw.map(\.floatValue)
    }
    var exists: Bool { v[0] > 0.5 }
    /// O personagem está separado em partes (o modo completo).
    var split: Bool { v[0] > 1.5 }
    var copied: Bool { v[2] > 0.5 }
    var locked: Bool { v[3] > 0.5 }
    subscript(param: Int) -> Float { v[Self.header + param] }
    private func limb(_ bit: Int) -> Bool { (Int(v[Self.header + CharacterParam.limbsFound]) >> bit) & 1 != 0 }
    /// O membro foi separado do tronco (`side` 0 = esquerda da imagem).
    func arm(_ side: Int) -> Bool { limb(side) }
    func leg(_ side: Int) -> Bool { limb(2 + side) }
    /// A mão (ou o pé) aparece e gira sozinha.
    func hand(_ side: Int) -> Bool { limb(side) && limb(8 + side) }
    func foot(_ side: Int) -> Bool { limb(2 + side) && limb(10 + side) }
    var arms: Bool { arm(0) || arm(1) }
    var legs: Bool { leg(0) || leg(1) }
    private func key(_ param: Int) -> Float { v[Self.header + CharacterParam.count + param] }
    var poseHere: Bool { CharacterParam.pose.contains { key($0) > 1.5 } }
    var animated: Bool { CharacterParam.pose.contains { key($0) > 0.5 } }
}

/// "Copiar de um vídeo": a leitura em curso e os ajustes dela; a regra mora no motor.
@MainActor final class CharacterCopyState: ObservableObject {
    @Published var running = false
    @Published var progress: Double = 0
    /// Chave do texto do erro (nil = sem erro).
    @Published var error: String?
    @Published var strength: Float = 100
    @Published var smoothing: Float = 40
    @Published var mirror = false
    @Published var head = true
    @Published var eyes = true
    @Published var mouth = true
    @Published var brows = true
    @Published var body = true

    var options: [NSNumber] {
        func f(_ on: Bool) -> Float { on ? 1 : 0 }
        return [strength / 100, smoothing / 100, f(mirror), f(head), f(eyes), f(mouth), f(brows), f(body)].map { NSNumber(value: $0) }
    }
}

extension AureaModel {
    /// nil sem motor; `exists` falso = a camada ainda não é personagem.
    func characterInfo(_ layer: Int64) -> CharacterInfo? { CharacterInfo(engine.character(layer)) }

    private func characterChanged() {
        characterRevision += 1
        refreshModel(force: true)
    }

    func characterSet(_ layer: Int64, _ params: [Int], _ values: [Float], continuing: Bool = false) {
        if status.playing != 0 { pause() }
        guard engine.characterSet(layer, params: params.map { NSNumber(value: $0) }, values: values.map { NSNumber(value: $0) },
                                  continuing: continuing) else { return }
        characterRevision += 1
    }

    func characterExpression(_ layer: Int64, _ index: Int) {
        if status.playing != 0 { pause() }
        if engine.characterExpression(layer, index: Int32(index)) { characterChanged() }
    }

    func characterBodyPose(_ layer: Int64, _ index: Int) {
        if status.playing != 0 { pause() }
        if engine.characterBodyPose(layer, index: Int32(index)) { characterChanged() }
    }

    func characterMotion(_ layer: Int64, _ index: Int, seconds: Float) {
        if status.playing != 0 { pause() }
        guard engine.characterMotion(layer, index: Int32(index), seconds: seconds) else { return }
        characterChanged()
        toast = AureaText.t("l2d_motion_done")
    }

    func characterPoseKey(_ layer: Int64) {
        if status.playing != 0 { pause() }
        if engine.characterPoseKey(layer) != 0 { characterChanged() }
    }

    func characterClearKeys(_ layer: Int64) {
        if status.playing != 0 { pause() }
        if engine.characterClearKeys(layer) { characterChanged() }
    }

    /// Refaz os keyframes do último vídeo com os ajustes de agora (não lê o vídeo de novo).
    /// `live` = dentro do arrasto da régua: a lista de camadas relê só ao soltar.
    func characterRetune(_ layer: Int64, live: Bool = false) {
        guard engine.characterRetune(layer, options: characterCopy.options, continuing: false) else { return }
        if live { characterRevision += 1 } else { characterChanged() }
    }

    /// `video` = camada de vídeo da timeline; 0 = o arquivo `file` (cópia temporária, apagada no fim).
    func characterCopyVideo(_ layer: Int64, video: Int64, file: URL? = nil) {
        let copy = characterCopy
        guard !copy.running else { return }
        if status.playing != 0 { pause() }
        copy.running = true
        copy.progress = 0
        copy.error = nil
        let native = engine, options = copy.options, generation = projectGeneration
        let poll = Timer.scheduledTimer(withTimeInterval: 0.12, repeats: true) { _ in
            Task { @MainActor in if copy.running { copy.progress = Double(min(max(native.characterProgress(), 0), 1)) } }
        }
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let frames = native.characterCopyVideo(layer, video: video, path: file?.path ?? "", options: options)
            if let file { try? FileManager.default.removeItem(at: file.deletingLastPathComponent()) }
            DispatchQueue.main.async {
                poll.invalidate()
                copy.running = false
                guard let self, self.projectGeneration == generation else { return }
                // Errc do motor (core/Result.hpp): 1 InvalidArgument, 3 NotFound, 25 Cancelled.
                switch -frames {
                case ..<0:
                    self.characterChanged()
                    self.toast = AureaText.t("l2d_video_done", Int(frames))
                case 25: break
                case 3: copy.error = "l2d_video_no_face"
                case 1: copy.error = "l2d_video_no_overlap"
                default: copy.error = "l2d_video_failed"
                }
            }
        }
    }
}

// MARK: - O painel

/// O painel do Live2D; com "Corrigir partes" aberto, as ferramentas de pintar.
@MainActor struct CharacterPanelView: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View { CharacterPanelSwitch(parts: model.characterParts) }
}

@MainActor private struct CharacterPanelSwitch: View {
    @ObservedObject var parts: CharacterPartsState
    var body: some View {
        if parts.layer != nil { CharacterPartsPanel(parts: parts) } else { CharacterMainPanel() }
    }
}

@MainActor private struct CharacterMainPanel: View {
    @EnvironmentObject private var model: AureaModel
    @State private var tab = CharacterMainPanel.face
    static let face = "live2d.rosto", expression = "live2d.expressao", motion = "live2d.movimento"
    static let video = "live2d.video", adjust = "live2d.ajustes"

    var body: some View {
        let _ = (model.characterRevision, model.status.playhead)
        let layer = model.primarySelection
        let info = layer.flatMap { model.characterInfo($0) }
        let ready = info?.exists == true
        let canKey = ready && info?.locked == false
        PanelFrame(rail: PanelRail(onBack: { model.panel = .none },
                                   keyframeLook: info?.poseHere == true ? .keyHere : info?.animated == true ? .animated : .none,
                                   onKeyframe: canKey ? { if let layer { model.characterPoseKey(layer) } } : nil,
                                   supportsAnimation: ready),
                   tabs: ready ? tabs : [], selectedTab: tab, onTab: { tab = $0 }) {
            VStack(alignment: .leading, spacing: 4) { content(layer, info) }
                .padding(.leading, 8).padding(.trailing, 12).padding(.top, 6).padding(.bottom, 10)
        }
    }

    private var tabs: [PanelTab] {
        [PanelTab(id: Self.face, label: AureaText.t("l2d_tab_face"), glyph: CupertinoGlyph.PersonCropCircle, tag: "live2d.aba.rosto"),
         PanelTab(id: Self.expression, label: AureaText.t("l2d_tab_expression"), glyph: CupertinoGlyph.Sparkles, tag: "live2d.aba.expressao"),
         PanelTab(id: Self.motion, label: AureaText.t("l2d_tab_motion"), glyph: CupertinoGlyph.Waveform, tag: "live2d.aba.movimento"),
         PanelTab(id: Self.video, label: AureaText.t("l2d_tab_video"), glyph: CupertinoGlyph.Videocam, tag: "live2d.aba.video"),
         PanelTab(id: Self.adjust, label: AureaText.t("l2d_tab_adjust"), glyph: CupertinoGlyph.SliderHorizontal3, tag: "live2d.aba.ajustes")]
    }

    @ViewBuilder private func content(_ layer: Int64?, _ info: CharacterInfo?) -> some View {
        if let layer, let info {
            if !info.exists {
                CharacterCreateFace(layer: layer)
            } else if info.locked {
                Live2DHint("editor_camada_bloqueada_desbloqueie_editar")
            } else if tab == Self.expression {
                CharacterExpressionFace(layer: layer, info: info)
            } else if tab == Self.motion {
                CharacterMotionFace(layer: layer, info: info)
            } else if tab == Self.video {
                CharacterVideoFace(layer: layer, copied: info.copied, copy: model.characterCopy)
            } else if tab == Self.adjust {
                CharacterAdjustFace(layer: layer, info: info)
            } else {
                CharacterControlsFace(layer: layer, info: info)
            }
        } else {
            Live2DHint("l2d_pick_image")
        }
    }
}

// MARK: - Criar

@MainActor private struct CharacterCreateFace: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    var body: some View {
        let row = model.editingLayers.first { $0.id == layer }
        if row?.kind != 2 {
            Live2DHint("l2d_pick_image")
        } else if row?.locked == true {
            Live2DHint("editor_camada_bloqueada_desbloqueie_editar")
        } else {
            Live2DHint(model.characterAlive ? "l2d_create_hint" : "l2d_create_still")
            NativePanelToggle(AureaText.t("l2d_alive"), checked: model.characterAlive) { model.characterAlive = $0 }
                .accessibilityIdentifier("live2d.sozinho")
            HStack(spacing: 6) {
                Live2DTile(title: AureaText.t("l2d_create"), glyph: CupertinoGlyph.WandStars, accent: true, id: "live2d.criar") {
                    model.characterCreate(layer)
                }
                Live2DPointsTile()
            }
            .padding(.top, 6)
        }
    }
}

/// Marcar olhos e boca à mão: o cartão do rig de rosto, com as alças no palco.
@MainActor private struct Live2DPointsTile: View {
    @EnvironmentObject private var model: AureaModel
    var body: some View {
        Live2DTile(title: AureaText.t("face_rig_adjust"), glyph: CupertinoGlyph.HandRaised, id: "live2d.pontos") {
            model.addFaceRig()
            model.openPanel(.effects)
        }
    }
}

// MARK: - Controles

private enum BodyPart: String, CaseIterable {
    case cabeca, olhos, boca, cabelo, corpo, bracos, maos, pernas
    var label: String {
        switch self {
        case .cabeca: return "l2d_pad_head"
        case .olhos: return "l2d_copy_eyes"
        case .boca: return "l2d_part_mouth"
        case .cabelo: return "l2d_part_hair"
        case .corpo: return "l2d_sway"
        case .bracos: return "l2d_part_arms"
        case .maos: return "l2d_part_hands"
        case .pernas: return "l2d_part_legs"
        }
    }
    func there(_ info: CharacterInfo) -> Bool {
        switch self {
        case .bracos: return info.arms
        case .maos: return info.hand(0) || info.hand(1)
        case .pernas: return info.legs
        case .cabelo: return info.split
        default: return true
        }
    }
}

/// As partes do corpo à vista, todas de uma vez; embaixo, só os controles da escolhida.
@MainActor private struct CharacterControlsFace: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let info: CharacterInfo
    @State private var part = BodyPart.cabeca
    @ObservedObject private var pads = CharacterPadsSwitch.shared

    var body: some View {
        if info.split {
            NativePanelToggle(AureaText.t("l2d_pads_on"), checked: pads.on) { pads.on = $0 }.accessibilityIdentifier("live2d.natela")
            if pads.on { Live2DHint("l2d_pads_hint") }
        }
        ForEach(0..<2, id: \.self) { row in
            HStack(spacing: 6) {
                ForEach(0..<4, id: \.self) { column in chip(BodyPart.allCases[row * 4 + column]) }
            }
            .padding(.bottom, 2)
        }
        controls
        Live2DHint("l2d_pose_hint")
    }

    private func chip(_ p: BodyPart) -> some View {
        let on = p == part
        return Button { part = p } label: {
            Text(AureaText.t(p.label)).font(.aurea(size: 12.5, weight: .semibold)).lineLimit(1).minimumScaleFactor(0.8)
                .foregroundStyle(on ? AureaColors.accent : p.there(info) ? AureaColors.text : AureaColors.muted)
                .padding(.horizontal, 3)
                .frame(maxWidth: .infinity).frame(height: 44)
                .background(RoundedRectangle(cornerRadius: 10).fill(on ? AureaColors.accentDim : AureaColors.chip))
                .overlay(RoundedRectangle(cornerRadius: 10).stroke(on ? AureaColors.accent : .clear, lineWidth: 1.5))
        }
        .buttonStyle(AureaPressStyle(shrink: 0.97))
        .accessibilityLabel(AureaText.t(p.label))
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier("live2d.parte.\(p.rawValue)")
    }

    @ViewBuilder private var controls: some View {
        switch part {
        case .cabeca: head
        case .olhos: CharacterEyesPart(layer: layer, info: info)
        case .boca: mouth
        case .cabelo: hair
        case .corpo: torso
        case .bracos: CharacterLimbPart(layer: layer, info: info, arm: true).id("bracos")
        case .maos: CharacterHandsPart(layer: layer, info: info)
        case .pernas: CharacterLimbPart(layer: layer, info: info, arm: false).id("pernas")
        }
    }

    @ViewBuilder private var head: some View {
        Live2DPad(label: AureaText.t("l2d_pad_head"), x: info[P.turn] / 30, y: info[P.nod] / 30, figure: .head, id: "live2d.cabeca") { x, y in
            model.characterSet(layer, [P.turn, P.nod], [x * 30, y * 30])
        }
        Live2DHint("l2d_pad_hint")
        Live2DRule(layer: layer, label: "l2d_tilt", value: info[P.tilt], range: -30...30, reset: 0, unit: "°", id: "live2d.inclinar", params: [P.tilt])
    }

    @ViewBuilder private var mouth: some View {
        Live2DRule(layer: layer, label: "l2d_mouth", value: info[P.mouth], range: 0...1, reset: 0, id: "live2d.boca", params: [P.mouth])
        Live2DRule(layer: layer, label: "l2d_smile", value: info[P.smile], range: -1...1, reset: 0, id: "live2d.sorriso", params: [P.smile])
        // − = redonda ("o"), + = esticada ("i"): o desenho de uma folha só não tem como.
        if info.split {
            Live2DRule(layer: layer, label: "l2d_mouth_form", value: info[P.mouthForm], range: -1...1, reset: 0, id: "live2d.boca.formato", params: [P.mouthForm])
        }
    }

    @ViewBuilder private var hair: some View {
        if info.split {
            Live2DPad(label: AureaText.t("l2d_pad_hair"), x: info[P.hairPullX], y: info[P.hairPullY], figure: .hair, id: "live2d.puxar") { x, y in
                model.characterSet(layer, [P.hairPullX, P.hairPullY], [x, y])
            }
            Live2DRule(layer: layer, label: "l2d_hair", value: info[P.hair], range: 0...1, reset: 0.5, id: "live2d.cabelo", params: [P.hair])
            Live2DHint("l2d_hair_hint")
        } else {
            Live2DHint("l2d_hair_none")
        }
    }

    @ViewBuilder private var torso: some View {
        Live2DRule(layer: layer, label: "l2d_lean", value: info[P.sway], range: -10...10, reset: 0, unit: "°", id: "live2d.corpo", params: [P.sway])
        Live2DRule(layer: layer, label: "l2d_breath", value: info[P.breath], range: 0...1, reset: 0.5, id: "live2d.corpo.respirar", params: [P.breath])
    }
}

@MainActor private struct CharacterEyesPart: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let info: CharacterInfo
    @State private var more = false

    var body: some View {
        Live2DPad(label: AureaText.t("l2d_pad_gaze"), x: info[P.gazeX], y: info[P.gazeY], figure: .eyes, id: "live2d.olhar") { x, y in
            model.characterSet(layer, [P.gazeX, P.gazeY], [x, y])
        }
        Live2DRule(layer: layer, label: "l2d_eyes", value: (info[P.eyeLeft] + info[P.eyeRight]) / 2, range: 0...1.5, reset: 1,
                   id: "live2d.olhos", params: [P.eyeLeft, P.eyeRight])
        Live2DRule(layer: layer, label: "l2d_brows", value: (info[P.browLeft] + info[P.browRight]) / 2, range: -1...1, reset: 0,
                   id: "live2d.sobrancelhas", params: [P.browLeft, P.browRight])
        AdvancedToggle(open: more, count: 4) { more.toggle() }
        if more { separate }
    }

    /// Cada olho e cada sobrancelha sozinhos.
    @ViewBuilder private var separate: some View {
        Live2DRule(layer: layer, label: "l2d_eye_left", value: info[P.eyeLeft], range: 0...1.5, reset: 1, id: "live2d.olho.esq", params: [P.eyeLeft])
        Live2DRule(layer: layer, label: "l2d_eye_right", value: info[P.eyeRight], range: 0...1.5, reset: 1, id: "live2d.olho.dir", params: [P.eyeRight])
        Live2DRule(layer: layer, label: "l2d_brow_left", value: info[P.browLeft], range: -1...1, reset: 0, id: "live2d.sobrancelha.esq", params: [P.browLeft])
        Live2DRule(layer: layer, label: "l2d_brow_right", value: info[P.browRight], range: -1...1, reset: 0, id: "live2d.sobrancelha.dir", params: [P.browRight])
    }
}

/// Um quadro por braço (ou perna), no lado em que ele está na imagem. Braço: para
/// cima levanta, para o lado dobra. Perna: para o lado abre, para cima dobra.
@MainActor private struct CharacterLimbPart: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let info: CharacterInfo
    let arm: Bool
    @State private var both = false

    private func found(_ side: Int) -> Bool { arm ? info.arm(side) : info.leg(side) }
    private var pair: Bool { found(0) && found(1) }

    var body: some View {
        if !found(0) && !found(1) {
            Live2DHint(arm ? "l2d_arms_none" : "l2d_legs_none")
            Live2DHint("l2d_limb_old")
        } else {
            HStack(spacing: 8) {
                if found(0) { pad(0) }
                if found(1) { pad(1) }
            }
            Live2DHint(arm ? "l2d_arm_hint" : "l2d_leg_hint")
            if pair { NativePanelToggle(AureaText.t("l2d_both"), checked: both) { both = $0 }.accessibilityIdentifier("live2d.juntos") }
            if !arm {
                if info.foot(0) { foot(0) }
                if info.foot(1) { foot(1) }
            }
        }
    }

    private func pad(_ side: Int) -> some View {
        let inward: Float = side == 0 ? 1 : -1
        let lift = arm ? P.armLift : P.legLift, bend = arm ? P.elbow : P.knee
        let up = info[lift + side], folded = info[bend + side]
        let label = arm ? (side == 0 ? "l2d_arm_left" : "l2d_arm_right") : (side == 0 ? "l2d_leg_left" : "l2d_leg_right")
        let x: Float = arm ? inward * folded / 100 : -inward * (up > 0 ? up / 60 : up / 45)
        let y: Float = arm ? -(up > 0 ? up / 120 : up / 60) : -folded / 80
        return Live2DPad(label: AureaText.t(label), x: x, y: y, figure: arm ? .arm : .leg, inward: CGFloat(inward),
                         id: arm ? "live2d.braco.\(side)" : "live2d.perna.\(side)") { px, py in
            move(side, inward, px, py)
        }
    }

    private func move(_ side: Int, _ inward: Float, _ px: Float, _ py: Float) {
        let lift = arm ? P.armLift : P.legLift, bend = arm ? P.elbow : P.knee
        let rise: Float = arm ? -py : -inward * px
        let reach: Float = arm ? (rise > 0 ? 120 : 60) : (rise > 0 ? 60 : 45)
        let raised = rise * reach
        let bent: Float = arm ? inward * px * 100 : -py * 80
        if both && pair {
            model.characterSet(layer, [lift, lift + 1, bend, bend + 1], [raised, raised, bent, bent])
        } else {
            model.characterSet(layer, [lift + side, bend + side], [raised, bent])
        }
    }

    private func foot(_ side: Int) -> some View {
        Live2DRule(layer: layer, label: side == 0 ? "l2d_foot_left" : "l2d_foot_right", value: info[P.foot + side], range: -45...45, reset: 0, unit: "°",
                   id: "live2d.pe.\(side)", params: both && info.foot(0) && info.foot(1) ? [P.foot, P.foot + 1] : [P.foot + side])
    }
}

@MainActor private struct CharacterHandsPart: View {
    let layer: Int64
    let info: CharacterInfo
    @State private var both = false

    var body: some View {
        if !info.hand(0) && !info.hand(1) {
            Live2DHint("l2d_hands_none")
            Live2DHint("l2d_limb_old")
        } else {
            if info.hand(0) { rule(0) }
            if info.hand(1) { rule(1) }
            if info.hand(0) && info.hand(1) {
                NativePanelToggle(AureaText.t("l2d_both"), checked: both) { both = $0 }.accessibilityIdentifier("live2d.juntos")
            }
            Live2DHint("l2d_hand_hint")
        }
    }

    private func rule(_ side: Int) -> some View {
        Live2DRule(layer: layer, label: side == 0 ? "l2d_hand_left" : "l2d_hand_right", value: info[P.hand + side], range: -60...60, reset: 0, unit: "°",
                   id: "live2d.mao.\(side)", params: both && info.hand(0) && info.hand(1) ? [P.hand, P.hand + 1] : [P.hand + side])
    }
}

/// Régua ligada a um ou dois controles do motor: em % (0..1, −1..1) ou na unidade dada.
@MainActor private struct Live2DRule: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let label: String
    let value: Float
    let range: ClosedRange<Float>
    let reset: Float
    var unit: String = "%"
    let id: String
    let params: [Int]
    var body: some View {
        let scale: Float = unit == "%" ? 100 : 1
        NativePanelRuler(label: AureaText.t(label), value: value * scale, step: unit == "%" ? 1 : (range.upperBound - range.lowerBound) / 120,
                         range: (range.lowerBound * scale)...(range.upperBound * scale), unit: unit, decimals: 0, reset: reset * scale,
                         keypad: true, identifier: id) { shown in
            model.characterSet(layer, params, params.map { _ in shown / scale })
        }
    }
}

private enum PadFigure { case head, eyes, hair, arm, leg }

/// Quadro de arrastar: o ponto é onde o rosto (ou o olhar, o braço, a perna) está.
/// Dois toques centralizam. `inward` = para que lado da tela fica o corpo (braço e perna).
@MainActor private struct Live2DPad: View {
    @EnvironmentObject private var model: AureaModel
    let label: String
    let x: Float
    let y: Float
    let figure: PadFigure
    var inward: CGFloat = 1
    let id: String
    let set: (Float, Float) -> Void
    @State private var from: (Float, Float)? = nil

    var body: some View {
        VStack(spacing: 3) {
            GeometryReader { geo in
                let reach = CGSize(width: geo.size.width * 0.42, height: geo.size.height * 0.42)
                Canvas { context, size in draw(&context, size) }
                    .contentShape(Rectangle())
                    .gesture(DragGesture(minimumDistance: 4)
                        .onChanged { v in
                            if from == nil { from = (x, y); model.beginGesture(label) }
                            guard let from else { return }
                            // O ponto anda junto com o dedo, sem pular para debaixo dele.
                            set((from.0 + Float(v.translation.width / reach.width)).clamped(to: -1...1),
                                (from.1 + Float(v.translation.height / reach.height)).clamped(to: -1...1))
                        }
                        .onEnded { _ in finish() })
                    .simultaneousGesture(TapGesture(count: 2).onEnded { jump(0, 0) })
            }
            .frame(height: 132)
            .background(AureaColors.chip)
            .clipShape(RoundedRectangle(cornerRadius: 12))
            .overlay(RoundedRectangle(cornerRadius: 12).stroke(AureaColors.muted.opacity(0.25), lineWidth: 1))
            .accessibilityElement()
            .accessibilityLabel(label)
            .accessibilityValue("\(Int((x * 100).rounded())), \(Int((y * 100).rounded()))")
            .accessibilityIdentifier(id)
            .accessibilityAction(named: AureaText.t("l2d_dir_left")) { jump(x - 0.2, y) }
            .accessibilityAction(named: AureaText.t("l2d_dir_right")) { jump(x + 0.2, y) }
            .accessibilityAction(named: AureaText.t("l2d_dir_up")) { jump(x, y - 0.2) }
            .accessibilityAction(named: AureaText.t("l2d_dir_down")) { jump(x, y + 0.2) }
            .accessibilityAction(named: AureaText.t("l2d_pad_center")) { jump(0, 0) }
            Text(label).font(.aurea(size: 12, weight: .semibold)).foregroundStyle(AureaColors.text).accessibilityHidden(true)
        }
        .frame(maxWidth: .infinity)
        .onDisappear(perform: finish)
    }

    private func finish() {
        guard from != nil else { return }
        from = nil
        model.endGesture()
    }

    private func jump(_ toX: Float, _ toY: Float) {
        model.beginGesture(label)
        set(toX.clamped(to: -1...1), toY.clamped(to: -1...1))
        model.endGesture()
    }

    /// Braço ou perna de palito: `open` e `bend` em graus, `outward` = lado de fora na tela.
    private static func limb(_ context: inout GraphicsContext, _ root: CGPoint, _ r: CGFloat, _ outward: CGFloat, _ open: CGFloat, _ bend: CGFloat,
                             _ ink: GraphicsContext.Shading) {
        let mid = live2DAlong(root, outward, open, r)
        let end = live2DAlong(mid, outward, open + bend, r)
        var p = Path()
        p.move(to: root); p.addLine(to: mid); p.addLine(to: end)
        context.stroke(p, with: ink, style: StrokeStyle(lineWidth: 5, lineCap: .round, lineJoin: .round))
        context.fill(live2DDisc(root, 5), with: ink)
        context.fill(live2DDisc(end, 4.5), with: ink)
    }

    /// O desenho vira e acena junto, para mostrar o que o gesto faz.
    private func draw(_ context: inout GraphicsContext, _ size: CGSize) {
        let c = CGPoint(x: size.width / 2, y: size.height / 2)
        let px = CGFloat(x.clamped(to: -1...1)), py = CGFloat(y.clamped(to: -1...1))
        var cross = Path()
        cross.move(to: CGPoint(x: c.x, y: 0)); cross.addLine(to: CGPoint(x: c.x, y: size.height))
        cross.move(to: CGPoint(x: 0, y: c.y)); cross.addLine(to: CGPoint(x: size.width, y: c.y))
        context.stroke(cross, with: .color(AureaColors.muted.opacity(0.35)), lineWidth: 1)
        let r = min(size.width, size.height) * 0.3
        let ink = GraphicsContext.Shading.color(AureaColors.text.opacity(0.45))
        let line = StrokeStyle(lineWidth: 1.6, lineCap: .round)
        switch figure {
        case .head:
            context.stroke(Path(ellipseIn: CGRect(x: c.x - r * 0.82, y: c.y - r, width: r * 1.64, height: r * 2)), with: ink, style: line)
            let f = CGPoint(x: c.x + px * r * 0.42, y: c.y + py * r * 0.36)
            for s in [CGFloat(-1), 1] {
                context.fill(Path(ellipseIn: CGRect(x: f.x + s * r * 0.32 - r * 0.08, y: f.y - r * 0.2, width: r * 0.16, height: r * 0.3)), with: ink)
            }
            context.stroke(live2DArc(CGPoint(x: f.x - r * 0.2, y: f.y + r * 0.4), CGPoint(x: f.x, y: f.y + r * 0.54),
                                     CGPoint(x: f.x + r * 0.2, y: f.y + r * 0.4)), with: ink, style: line)
        case .eyes:
            for s in [CGFloat(-1), 1] {
                let e = CGPoint(x: c.x + s * r * 0.95, y: c.y)
                context.stroke(Path(ellipseIn: CGRect(x: e.x - r * 0.7, y: e.y - r * 0.5, width: r * 1.4, height: r)), with: ink, style: line)
                context.fill(live2DDisc(CGPoint(x: e.x + px * r * 0.36, y: e.y + py * r * 0.2), r * 0.26), with: ink)
            }
        case .hair:
            context.stroke(Path(ellipseIn: CGRect(x: c.x - r * 0.66, y: c.y - r * 0.8, width: r * 1.32, height: r * 1.6)), with: ink, style: line)
            // Três mechas de cada lado, que vão para onde o dedo puxa.
            for s in [CGFloat(-1), 1] {
                for k in 0..<3 {
                    let from = CGPoint(x: c.x + s * r * (0.35 + 0.16 * CGFloat(k)), y: c.y - r * (0.72 - 0.2 * CGFloat(k)))
                    let to = CGPoint(x: from.x + s * r * 0.35 + px * r * 0.9, y: c.y + r * 0.95 + py * r * 0.45)
                    context.stroke(live2DArc(from, CGPoint(x: from.x + s * r * 0.35, y: c.y), to), with: ink, style: StrokeStyle(lineWidth: 2.2, lineCap: .round))
                }
            }
        case .arm:
            Self.limb(&context, CGPoint(x: c.x + inward * r * 0.6, y: c.y - r * 0.2), r, -inward, 18 + (py < 0 ? -py * 120 : -py * 60), px * inward * 100, ink)
        case .leg:
            let out = -inward * px
            Self.limb(&context, CGPoint(x: c.x + inward * r * 0.3, y: c.y - r), r, -inward, 6 + (out > 0 ? out * 60 : out * 45), py * 80, ink)
        }
        let dot = CGPoint(x: c.x + px * size.width * 0.42, y: c.y + py * size.height * 0.42)
        context.fill(live2DDisc(dot, 15), with: .color(AureaColors.accent.opacity(0.25)))
        context.fill(live2DDisc(dot, 8), with: .color(AureaColors.accent))
    }
}

/// Ponto a `length` de `from`, aberto `degrees` para o lado `side` a partir de "para baixo".
private func live2DAlong(_ from: CGPoint, _ side: CGFloat, _ degrees: CGFloat, _ length: CGFloat) -> CGPoint {
    let a = degrees * .pi / 180
    return CGPoint(x: from.x + side * length * sin(a), y: from.y + length * cos(a))
}

private func live2DArc(_ a: CGPoint, _ control: CGPoint, _ b: CGPoint) -> Path {
    var p = Path()
    p.move(to: a)
    p.addQuadCurve(to: b, control: control)
    return p
}

private func live2DDisc(_ c: CGPoint, _ r: CGFloat) -> Path { Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: r * 2, height: r * 2)) }

// MARK: - Expressão

/// O desenho de cada expressão: olhos, boca e sobrancelhas, na escala dos controles.
private struct MiniFace {
    let label: String
    let eyeL: CGFloat, eyeR: CGFloat, smile: CGFloat, mouth: CGFloat, browL: CGFloat, browR: CGFloat
    var gaze: CGFloat = 0
    var tilt: Double = 0

    /// Na ordem de `Engine::character_expression`.
    static let all: [MiniFace] = [
        MiniFace(label: "l2d_ex_neutral", eyeL: 1, eyeR: 1, smile: 0, mouth: 0, browL: 0, browR: 0),
        MiniFace(label: "l2d_ex_happy", eyeL: 0.9, eyeR: 0.9, smile: 0.8, mouth: 0, browL: 0.35, browR: 0.35),
        MiniFace(label: "l2d_ex_laughing", eyeL: 0, eyeR: 0, smile: 1, mouth: 0.6, browL: 0.6, browR: 0.6),
        MiniFace(label: "l2d_ex_sad", eyeL: 0.65, eyeR: 0.65, smile: -0.8, mouth: 0, browL: 0.45, browR: 0.45),
        MiniFace(label: "l2d_ex_angry", eyeL: 0.78, eyeR: 0.78, smile: -0.55, mouth: 0, browL: -1, browR: -1),
        MiniFace(label: "l2d_ex_surprised", eyeL: 1, eyeR: 1, smile: 0, mouth: 0.75, browL: 1, browR: 1),
        MiniFace(label: "l2d_ex_shy", eyeL: 0.72, eyeR: 0.72, smile: 0.4, mouth: 0, browL: 0, browR: 0, gaze: -0.8, tilt: -10),
        MiniFace(label: "l2d_ex_wink", eyeL: 1, eyeR: 0, smile: 0.6, mouth: 0, browL: 0.4, browR: -0.3, tilt: 8),
        MiniFace(label: "l2d_ex_sleepy", eyeL: 0.28, eyeR: 0.28, smile: 0, mouth: 0, browL: -0.15, browR: -0.15),
        MiniFace(label: "l2d_ex_smug", eyeL: 0.9, eyeR: 0.75, smile: 0.45, mouth: 0, browL: 0.9, browR: -0.45, gaze: 0.5, tilt: -6),
    ]
}

/// Abertura (graus, a partir de "para baixo") de braço, antebraço e perna, esquerda e direita.
private struct MiniBody {
    let label: String
    let left: (CGFloat, CGFloat), right: (CGFloat, CGFloat)
    var legs: CGFloat = 6

    /// Na ordem de `Engine::character_body_pose`.
    static let all: [MiniBody] = [
        MiniBody(label: "l2d_bp_drawing", left: (18, 10), right: (18, 10)),
        MiniBody(label: "l2d_bp_open", left: (86, 88), right: (86, 88)),
        MiniBody(label: "l2d_bp_up", left: (148, 170), right: (148, 170)),
        MiniBody(label: "l2d_bp_wave", left: (18, 10), right: (70, 168)),
        MiniBody(label: "l2d_bp_waist", left: (42, -48), right: (42, -48)),
        MiniBody(label: "l2d_bp_step", left: (20, 12), right: (20, 12), legs: 20),
    ]
}

@MainActor private struct CharacterExpressionFace: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let info: CharacterInfo
    var body: some View {
        if info.arms || info.legs {
            title("l2d_body_poses")
            HStack(spacing: 5) {
                ForEach(0..<6, id: \.self) { index in pose(index) }
            }
            title("l2d_face_poses")
        }
        Live2DHint("l2d_expression_hint")
        ForEach(0..<2, id: \.self) { row in
            HStack(spacing: 6) {
                ForEach(0..<5, id: \.self) { column in card(row * 5 + column) }
            }
        }
    }

    private func title(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 4)
            .accessibilityAddTraits(.isHeader)
    }

    private func pose(_ index: Int) -> some View {
        let body = MiniBody.all[index]
        let name = AureaText.t(body.label)
        return Button { model.characterBodyPose(layer, index) } label: {
            VStack(spacing: 3) {
                Canvas { context, size in Self.draw(&context, size, body) }.frame(width: 42, height: 42)
                Text(name).font(.aurea(size: 10, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1).minimumScaleFactor(0.75)
            }
            .padding(.horizontal, 2)
            .frame(maxWidth: .infinity).frame(height: 78)
            .background(RoundedRectangle(cornerRadius: 10).fill(AureaColors.chip))
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .accessibilityLabel(name)
        .accessibilityIdentifier("live2d.pose.\(index)")
    }

    private static func draw(_ context: inout GraphicsContext, _ size: CGSize, _ b: MiniBody) {
        let u = min(size.width, size.height), c = size.width / 2
        var line = Path()
        line.move(to: CGPoint(x: c, y: u * 0.3)); line.addLine(to: CGPoint(x: c, y: u * 0.6))
        for s in [CGFloat(-1), 1] {
            let arm = s < 0 ? b.left : b.right
            let shoulder = CGPoint(x: c + s * u * 0.07, y: u * 0.32)
            let elbow = live2DAlong(shoulder, s, arm.0, u * 0.18)
            line.move(to: shoulder); line.addLine(to: elbow)
            line.addLine(to: live2DAlong(elbow, s, arm.1, u * 0.18))
            let hip = CGPoint(x: c + s * u * 0.04, y: u * 0.62)
            line.move(to: hip); line.addLine(to: live2DAlong(hip, s, b.legs, u * 0.34))
        }
        let ink = GraphicsContext.Shading.color(AureaColors.text)
        context.stroke(line, with: ink, style: StrokeStyle(lineWidth: 2.4, lineCap: .round, lineJoin: .round))
        context.fill(live2DDisc(CGPoint(x: c, y: u * 0.14), u * 0.12), with: ink)
    }

    private func card(_ index: Int) -> some View {
        let face = MiniFace.all[index]
        let name = AureaText.t(face.label)
        return Button { model.characterExpression(layer, index) } label: {
            VStack(spacing: 3) {
                Canvas { context, size in Self.draw(&context, size, face) }.frame(width: 40, height: 40)
                Text(name).font(.aurea(size: 10.5, weight: .semibold)).foregroundStyle(AureaColors.text).lineLimit(1).minimumScaleFactor(0.8)
            }
            .padding(.horizontal, 2)
            .frame(maxWidth: .infinity).frame(height: 78)
            .background(RoundedRectangle(cornerRadius: 10).fill(AureaColors.chip))
        }
        .buttonStyle(AureaPressStyle(shrink: 0.96))
        .accessibilityLabel(name)
        .accessibilityIdentifier("live2d.expressao.\(index)")
    }

    private static func draw(_ context: inout GraphicsContext, _ size: CGSize, _ f: MiniFace) {
        let c = CGPoint(x: size.width / 2, y: size.height / 2)
        let r = min(size.width, size.height) * 0.46
        context.translateBy(x: c.x, y: c.y)
        context.rotate(by: .degrees(f.tilt))
        let ink = GraphicsContext.Shading.color(AureaColors.text)
        let line = StrokeStyle(lineWidth: 1.7, lineCap: .round)
        context.fill(live2DDisc(.zero, r), with: .color(AureaColors.text.opacity(0.12)))
        context.stroke(live2DDisc(.zero, r), with: ink, style: line)
        for s in [CGFloat(-1), 1] {
            let open = s < 0 ? f.eyeL : f.eyeR
            let brow = s < 0 ? f.browL : f.browR
            let e = CGPoint(x: s * r * 0.38 + f.gaze * r * 0.12, y: -r * 0.1)
            if open < 0.1 {
                context.stroke(live2DArc(CGPoint(x: e.x - r * 0.17, y: e.y + r * 0.04), CGPoint(x: e.x, y: e.y - r * 0.14),
                                         CGPoint(x: e.x + r * 0.17, y: e.y + r * 0.04)), with: ink, style: line)
            } else {
                context.fill(Path(ellipseIn: CGRect(x: e.x - r * 0.1, y: e.y - r * 0.17 * open, width: r * 0.2, height: r * 0.34 * open)), with: ink)
            }
            // Brava: a ponta de dentro desce.
            let by = -r * (0.45 + 0.1 * brow)
            var b = Path()
            b.move(to: CGPoint(x: s * r * 0.55, y: by))
            b.addLine(to: CGPoint(x: s * r * 0.2, y: by + (brow < 0 ? -brow * r * 0.18 : 0)))
            context.stroke(b, with: ink, style: StrokeStyle(lineWidth: 1.5, lineCap: .round))
        }
        let y = r * 0.42
        if f.mouth > 0.05 && f.smile > 0.3 {
            var open = live2DArc(CGPoint(x: -r * 0.32, y: y - r * 0.08), CGPoint(x: 0, y: y + r * 0.6), CGPoint(x: r * 0.32, y: y - r * 0.08))
            open.closeSubpath()
            context.fill(open, with: ink)
        } else if f.mouth > 0.05 {
            context.fill(Path(ellipseIn: CGRect(x: -r * 0.13, y: y - r * 0.16, width: r * 0.26, height: r * 0.36)), with: ink)
        } else {
            let edge = y - f.smile * r * 0.1
            context.stroke(live2DArc(CGPoint(x: -r * 0.28, y: edge), CGPoint(x: 0, y: y + f.smile * r * 0.3), CGPoint(x: r * 0.28, y: edge)),
                           with: ink, style: line)
        }
    }
}

// MARK: - Movimento

@MainActor private struct CharacterMotionFace: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let info: CharacterInfo
    @State private var seconds: Float = 2

    /// Na ordem de `Engine::character_motion`.
    private static let motions: [(String, Character)] = [
        ("l2d_mv_yes", CupertinoGlyph.CheckmarkAlt), ("l2d_mv_no", CupertinoGlyph.Xmark),
        ("l2d_mv_talk", CupertinoGlyph.BubbleLeft), ("l2d_mv_dance", CupertinoGlyph.MusicNote2),
        ("l2d_mv_look", CupertinoGlyph.Eye), ("l2d_mv_laugh", CupertinoGlyph.Star),
        ("l2d_mv_sway", CupertinoGlyph.ArrowLeftRight), ("l2d_mv_shake", CupertinoGlyph.Bolt),
        ("l2d_mv_wave", CupertinoGlyph.HandRaised), ("l2d_mv_cheer", CupertinoGlyph.Sparkles),
        ("l2d_mv_walk", CupertinoGlyph.Hare),
    ]

    /// Acenar e comemorar pedem um braço; andar, as pernas.
    private func able(_ index: Int) -> Bool { index < 8 || (index == 10 ? info.legs : info.arms) }

    @ViewBuilder private func tile(_ index: Int) -> some View {
        if index < Self.motions.count {
            Live2DTile(title: AureaText.t(Self.motions[index].0), glyph: Self.motions[index].1, enabled: able(index), id: "live2d.movimento.\(index)") {
                model.characterMotion(layer, index, seconds: seconds)
            }
        } else {
            Color.clear.frame(maxWidth: .infinity).frame(height: 60).accessibilityHidden(true)
        }
    }

    var body: some View {
        Live2DHint("l2d_motion_hint")
        ForEach(0..<3, id: \.self) { row in
            HStack(spacing: 6) {
                ForEach(0..<4, id: \.self) { column in tile(row * 4 + column) }
            }
        }
        if !info.arms && !info.legs { Live2DHint("l2d_motion_limbs") }
        NativePanelRuler(label: AureaText.t("l2d_motion_time"), value: seconds, step: 0.1, range: 0.4...30, unit: "s", decimals: 1, reset: 2,
                         keypad: true, identifier: "live2d.duracao") { seconds = $0 }
    }
}

// MARK: - Vídeo

@MainActor private struct CharacterVideoFace: View {
    @EnvironmentObject private var model: AureaModel
    let layer: Int64
    let copied: Bool
    @ObservedObject var copy: CharacterCopyState
    @State private var picking = false

    var body: some View {
        Group {
            if copy.running { reading } else { choose }
        }
        .sheet(isPresented: $picking) {
            ShellMediaPicker(selectionLimit: 1, filter: .videos) { files in
                picking = false
                if let file = files.first(where: { $0.1 })?.0 { model.characterCopyVideo(layer, video: 0, file: file) }
            }
            .ignoresSafeArea()
        }
    }

    private var reading: some View {
        VStack(spacing: 10) {
            Text(AureaText.t("l2d_video_reading", Int(copy.progress * 100)))
                .font(.aurea(size: 15, weight: .bold)).foregroundStyle(AureaColors.text).frame(maxWidth: .infinity)
                .accessibilityAddTraits(.updatesFrequently)
                .accessibilityIdentifier("live2d.video.lendo")
            ProgressView(value: copy.progress).tint(AureaColors.accent)
            Live2DTile(title: AureaText.t("common_cancel"), glyph: CupertinoGlyph.Xmark, id: "live2d.video.cancelar") {
                model.engine.characterCancel()
            }
        }
        .padding(.top, 6)
    }

    private var choose: some View {
        VStack(alignment: .leading, spacing: 4) {
            Live2DHint("l2d_video_hint")
            if let error = copy.error {
                Text(AureaText.t(error)).font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.accent)
                    .fixedSize(horizontal: false, vertical: true).accessibilityIdentifier("live2d.video.erro")
            }
            Live2DTile(title: AureaText.t("l2d_video_gallery"), glyph: CupertinoGlyph.PhotoOnRectangle, accent: !copied, id: "live2d.video.galeria") {
                picking = true
            }
            timelineVideos
            if copied { tune }
        }
    }

    @ViewBuilder private var timelineVideos: some View {
        let videos = Array(model.editingLayers.filter { $0.kind == 1 }.prefix(12))
        if !videos.isEmpty {
            title("l2d_video_timeline")
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 6), GridItem(.flexible(), spacing: 6)], spacing: 6) {
                ForEach(videos) { video in
                    Live2DTile(title: video.name.isEmpty ? AureaText.t("target_video") : video.name, glyph: CupertinoGlyph.Videocam, id: "live2d.video.camada") {
                        model.characterCopyVideo(layer, video: video.id)
                    }
                }
            }
        }
    }

    /// Ajustes do movimento copiado: refaz os keyframes, sem ler o vídeo de novo.
    @ViewBuilder private var tune: some View {
        title("l2d_video_tune")
        percent("l2d_strength", \.strength, max: 200, reset: 100, id: "live2d.intensidade")
        percent("l2d_smooth", \.smoothing, max: 100, reset: 40, id: "live2d.suavidade")
        toggle("l2d_mirror", \.mirror, id: "live2d.espelhar")
        toggle("l2d_pad_head", \.head, id: "live2d.copiar.cabeca")
        toggle("l2d_copy_eyes", \.eyes, id: "live2d.copiar.olhos")
        toggle("l2d_mouth", \.mouth, id: "live2d.copiar.boca")
        toggle("l2d_brows", \.brows, id: "live2d.copiar.sobrancelhas")
        toggle("l2d_sway", \.body, id: "live2d.copiar.corpo")
    }

    private func title(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 6)
            .accessibilityAddTraits(.isHeader)
    }

    private func percent(_ label: String, _ key: ReferenceWritableKeyPath<CharacterCopyState, Float>, max: Float, reset: Float, id: String) -> some View {
        NativePanelRuler(label: AureaText.t(label), value: copy[keyPath: key], step: 1, range: 0...max, unit: "%", decimals: 0, reset: reset,
                         keypad: true, identifier: id) {
            copy[keyPath: key] = $0
            model.characterRetune(layer, live: true)
        }
    }

    private func toggle(_ label: String, _ key: ReferenceWritableKeyPath<CharacterCopyState, Bool>, id: String) -> some View {
        NativePanelToggle(AureaText.t(label), checked: copy[keyPath: key]) {
            copy[keyPath: key] = $0
            model.characterRetune(layer)
        }
        .accessibilityIdentifier(id)
    }
}

// MARK: - Ajustes

@MainActor private struct CharacterAdjustFace: View {
    @EnvironmentObject private var model: AureaModel
    /// O que mexe sem keyframe, com os valores de fábrica do motor (character_create).
    private static let alive = [P.blink, P.idle, P.breath]
    private static let aliveDefaults: [Float] = [1, 0.7, 0.5]
    let layer: Int64
    let info: CharacterInfo

    var body: some View {
        let alive = Self.alive.contains { info[$0] > 0 }
        NativePanelToggle(AureaText.t("l2d_alive"), checked: alive) { on in
            // Um toque = um passo de desfazer: os três juntos, no valor de fábrica ou em zero.
            model.characterSet(layer, Self.alive, on ? Self.aliveDefaults : Self.alive.map { _ in 0 })
            model.refreshModel(force: true)
        }
        .accessibilityIdentifier("live2d.sozinho")
        Live2DHint(alive ? "l2d_alive_hint" : "l2d_alive_off")
        Live2DRule(layer: layer, label: "l2d_blink", value: info[P.blink], range: 0...1, reset: 1, id: "live2d.piscar", params: [P.blink])
        Live2DRule(layer: layer, label: "l2d_idle", value: info[P.idle], range: 0...1, reset: 0.7, id: "live2d.balancar", params: [P.idle])
        Live2DRule(layer: layer, label: "l2d_breath", value: info[P.breath], range: 0...1, reset: 0.5, id: "live2d.respirar", params: [P.breath])
        Live2DRule(layer: layer, label: "l2d_breath_rate", value: info[P.breathRate], range: 4...40, reset: 14, unit: "", id: "live2d.ritmo",
                   params: [P.breathRate])
        HStack(spacing: 6) {
            if !info.split {
                Live2DTile(title: AureaText.t("face_rig_split"), glyph: CupertinoGlyph.RectangleStack, accent: true, id: "live2d.separar") {
                    model.characterCreate(layer)
                }
                Live2DPointsTile()
            } else {
                Live2DTile(title: AureaText.t("l2d_fix"), glyph: CupertinoGlyph.Paintbrush, accent: true, id: "live2d.corrigir") {
                    model.characterPartsOpen(layer)
                }
            }
            if info.split, model.editingLayers.first(where: { $0.id == layer })?.kind == 12 {
                Live2DTile(title: AureaText.t("l2d_open_layers"), glyph: CupertinoGlyph.RectangleStack, id: "live2d.partes") { model.openGroup(layer) }
            }
            Live2DTile(title: AureaText.t("l2d_clear"), glyph: CupertinoGlyph.Trash, enabled: info.animated, id: "live2d.limpar") {
                model.characterClearKeys(layer)
            }
        }
        .padding(.top, 6)
    }
}

// MARK: - Peças

private struct Live2DHint: View {
    let key: String
    init(_ key: String) { self.key = key }
    var body: some View {
        Text(AureaText.t(key)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
            .fixedSize(horizontal: false, vertical: true).padding(.vertical, 2)
    }
}

/// O bloco de ação dos painéis do Aurea (ícone + nome, 60 pt; `accent` = a ação principal).
@MainActor private struct Live2DTile: View {
    let title: String
    let glyph: Character
    var enabled = true
    var accent = false
    let id: String
    let action: () -> Void
    var body: some View {
        let tint: Color = !enabled ? AureaColors.railDisabled : accent ? AureaColors.accent : AureaColors.text
        Button(action: action) {
            VStack(spacing: 4) {
                CupertinoGlyph.text(glyph, size: 20, color: tint)
                Text(title).font(.aurea(size: 10.5, weight: .semibold)).foregroundStyle(tint).lineLimit(2).multilineTextAlignment(.center)
            }
            .padding(.horizontal, 2)
            .frame(maxWidth: .infinity).frame(height: 60)
            .background(RoundedRectangle(cornerRadius: 10).fill(accent && enabled ? AureaColors.accentDim : AureaColors.chip))
            .overlay(RoundedRectangle(cornerRadius: 10).stroke(accent && enabled ? AureaColors.accent : .clear, lineWidth: 1.5))
        }
        .buttonStyle(AureaPressStyle(shrink: 1))
        .disabled(!enabled)
        .accessibilityLabel(title)
        .accessibilityIdentifier(id)
    }
}
