import SwiftUI

// =============================================================================
// FANTOCHE no palco — port de editor/PuppetStage.kt (Android).
//
// "Editar pinos" no cartão do efeito aurea.distort.puppet liga o modo: a malha
// deformada (clara) e os pinos (pontos amarelos; o escolhido cheio) aparecem
// sobre a camada. Tocar na camada = pino novo; arrastar um pino = move ao vivo
// (auto-key do palco no cabeçote; o arrasto inteiro é UM passo de desfazer);
// segurar = apaga; "Concluir" sai. Mesmo padrão da Malha de deformação
// (MeshWarpStage.swift): o motor guarda e resolve (Engine::query_puppet e
// família) em fração da caixa da camada; aqui só dedo e desenho.
// =============================================================================
@MainActor final class PuppetStageState: ObservableObject {
    static let shared = PuppetStageState()
    static let pinFloats = 4
    static var type: UInt32 { fxEffectTypeId("aurea.distort.puppet") }

    @Published var layer: Int64 = 0
    @Published var effect: Int32 = -1
    @Published var editing = false
    /// Pino escolhido (índice do motor); −1 = nenhum.
    @Published var selected = -1
    @Published var revision = 0
    /// A doca (o antigo Rig) pediu o modo de pinos nesta camada.
    var pendingEdit: Int64 = 0
    /// 0.4.5: "Grupo" ligado — tocar num pino põe/tira ele do grupo que gira em volta do escolhido (o pivô).
    @Published var grouping = false
    /// Pinos do grupo (bit i = pino i; o pivô nunca entra).
    @Published var group: Int32 = 0
    /// 1.1.6 — aba do rig no cartão: 0 pinos, 1 malha, 2 balanço, 3 parâmetros (PuppetRigTools, abaixo).
    @Published var tab = 0
    @Published var showMesh = true
    /// Vaga do balanço escolhido; −1 = o primeiro.
    @Published var chain = -1
    /// Montando um balanço: os pinos tocados, da raiz à ponta; nil = fora desse modo.
    @Published var picking: [Int]? = nil
    /// Parâmetro do rig escolhido (−1 nenhum) e "Editar pose" (arrastar grava a pose).
    @Published var param = -1
    @Published var posing = false
    /// Pinos de dobra (a linha do tempo mostra a trilha do ângulo deles). Só leitura.
    var bendPins: Set<Int> = []

    private func resetRig() { chain = -1; picking = nil; param = -1; posing = false }
    /// Raio do anel de girar o grupo (pt) e a folga do toque nele; alcance do toque num pino (era 24).
    static let ringRadius: CGFloat = 56
    static let ringReach: CGFloat = 16
    static let pinReach: CGFloat = 32

    /// Pinos que giram em volta do escolhido (sem o próprio pivô).
    func ringMask() -> Int32 { selected >= 0 && selected < 31 ? group & ~(Int32(1) << Int32(selected)) : 0 }

    func open(_ layerId: Int64, _ effectId: Int32) {
        if layer != layerId || effect != effectId { selected = -1; editing = false; grouping = false; group = 0; resetRig() }
        layer = layerId
        effect = effectId
        if pendingEdit == layerId { editing = true; pendingEdit = 0 }
    }
    func close(_ effectId: Int32) {
        guard effect == effectId else { return }
        effect = -1
        editing = false
        selected = -1
        grouping = false
        group = 0
        resetRig()
    }
    func active(_ model: AureaModel) -> Bool {
        guard editing, effect >= 0, model.selection.count == 1, model.primarySelection == layer,
              let l = model.selectedLayer else { return false }
        return !l.locked
    }
}

// Os embrulhos do motor (puppetPins, puppetMovePin, openPuppetTool...) moram
// em AureaModel.swift, como os do resto do palco.

private let pinYellow = Color(red: 1.0, green: 0.84, blue: 0.04)
private let pinGroup = Color(red: 0.31, green: 0.76, blue: 1.0)

private func puppetToComp(_ c: [Float], _ u: Float, _ v: Float) -> CGPoint {
    CGPoint(x: CGFloat(c[0] + u * (c[2] - c[0]) + v * (c[6] - c[0])),
            y: CGFloat(c[1] + u * (c[3] - c[1]) + v * (c[7] - c[1])))
}

private func puppetToUv(_ c: [Float], _ x: Float, _ y: Float) -> (Float, Float)? {
    let ax = c[2] - c[0], ay = c[3] - c[1], bx = c[6] - c[0], by = c[7] - c[1]
    let det = ax * by - ay * bx
    guard abs(det) > 1e-6 else { return nil }
    let px = x - c[0], py = y - c[1]
    return ((px * by - py * bx) / det, (ax * py - ay * px) / det)
}

/// Malha + pinos. Cobre o preview só no modo de pinos.
@MainActor struct PuppetStageOverlay: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var puppet = PuppetStageState.shared
    @ObservedObject private var viewZoom = StageViewZoom.shared
    @State private var started = false
    @State private var hit = -1
    @State private var moved = false
    @State private var sent = false
    @State private var removed = false
    @State private var hold: Task<Void, Never>? = nil
    /// 0.4.5: arrasto no anel do grupo, pinos sob o dedo e se o escolhido estava entre eles.
    @State private var ringDrag = false
    @State private var last: CGPoint = .zero
    @State private var hits: [Int] = []
    @State private var keepCurrent = false

    var body: some View {
        if puppet.active(model) {
            GeometryReader { geo in
                let placed = StageZoomMath.fit(size: geo.size,
                                               composition: CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)),
                                               zoom: viewZoom.zoom, pan: viewZoom.pan)
                let pins = model.puppetPins(puppet.layer, effect: puppet.effect)
                Canvas { context, _ in
                    _ = puppet.revision
                    _ = model.status.playhead
                    draw(&context, pins, placed.scale, placed.origin)
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0)
                    .onChanged { v in changed(v, placed.scale, placed.origin) }
                    .onEnded { v in ended(v, placed.scale, placed.origin) })
                .accessibilityElement(children: .contain)
                .accessibilityLabel(AureaText.t("fx_name_puppet"))
                .accessibilityHint(AureaText.t("puppet_hint"))
                .accessibilityIdentifier("stage.puppet")
                .overlay { pinElements(pins, placed.scale, placed.origin) }
            }
        }
    }

    /// Cada pino é um elemento de acessibilidade (VoiceOver: escolher / apagar /
    /// grupo). Fora do `body` para o verificador de tipos do Swift dar conta.
    @ViewBuilder
    private func pinElements(_ pins: [Float], _ fit: CGFloat, _ origin: CGPoint) -> some View {
        let step = PuppetStageState.pinFloats
        let starts: [Int] = Array(stride(from: 0, to: pins.count - step + 1, by: step))
        ForEach(starts, id: \.self) { k in
            pinElement(pins, k, fit, origin)
        }
    }

    private func pinElement(_ pins: [Float], _ k: Int, _ fit: CGFloat, _ origin: CGPoint) -> some View {
        let index = Int(pins[k])
        let u = pins[k + 1], v = pins[k + 2]
        let traits: AccessibilityTraits = index == puppet.selected ? [.isButton, .isSelected] : .isButton
        return Color.clear.frame(width: 28, height: 28).position(screen(u, v, fit, origin))
            .accessibilityElement()
            .accessibilityLabel(AureaText.t("puppet_pin_a11y", index + 1))
            .accessibilityAddTraits(traits)
            .accessibilityAction { puppet.selected = index }
            .accessibilityAction(named: Text(AureaText.t("common_delete"))) { removePin(index) }
            .accessibilityAction(named: Text(AureaText.t("puppet_group"))) { toggleGroup(index) }
            .accessibilityAction(named: Text(AureaText.t("puppet_group_rotate", index + 1))) { rotateGroup(index, u, v) }
            .allowsHitTesting(false)
    }

    private func removePin(_ index: Int) {
        model.puppetRemovePin(puppet.layer, effect: puppet.effect, pin: Int32(index))
        puppet.group &= ~(Int32(1) << Int32(index))
        puppet.revision += 1
    }

    /// VoiceOver: põe/tira o pino do grupo (o escolhido é o pivô).
    private func toggleGroup(_ index: Int) {
        if puppet.selected < 0 { puppet.selected = index }
        else if index != puppet.selected { puppet.group ^= Int32(1) << Int32(index) }
        puppet.revision += 1
    }

    /// VoiceOver: um quarto de volta do grupo em volta deste pino (pivô).
    private func rotateGroup(_ index: Int, _ u: Float, _ v: Float) {
        guard index == puppet.selected, puppet.ringMask() != 0 else { return }
        if model.puppetRotatePins(puppet.layer, effect: puppet.effect, pivot: Int32(index), mask: puppet.ringMask(),
                                  u0: u + 0.1, v0: v, u1: u, v1: v + 0.1, continuing: false) {
            puppet.revision += 1
            model.refreshModel(force: true)
        }
    }

    private func corners() -> [Float]? {
        var c: [Float] = []
        return StageGeom.corners(model.detail, &c) && c.count == 8 ? c : nil
    }

    private func screen(_ u: Float, _ v: Float, _ fit: CGFloat, _ origin: CGPoint) -> CGPoint {
        guard let c = corners() else { return .zero }
        let q = puppetToComp(c, u, v)
        return CGPoint(x: origin.x + q.x * fit, y: origin.y + q.y * fit)
    }

    private func draw(_ context: inout GraphicsContext, _ pins: [Float], _ fit: CGFloat, _ origin: CGPoint) {
        guard corners() != nil else { return }
        let group = puppet.ringMask()
        // Malha deformada: triângulos em traço fino e claro.
        let mesh = puppet.showMesh ? model.puppetMesh(puppet.layer, effect: puppet.effect) : []
        if mesh.count >= 6 {
            var path = Path()
            var i = 0
            while i + 5 < mesh.count {
                path.move(to: screen(mesh[i], mesh[i + 1], fit, origin))
                path.addLine(to: screen(mesh[i + 2], mesh[i + 3], fit, origin))
                path.addLine(to: screen(mesh[i + 4], mesh[i + 5], fit, origin))
                path.closeSubpath()
                i += 6
            }
            context.stroke(path, with: .color(.white.opacity(0.55)), lineWidth: 1)
        }
        // 1.1.6: balanços (linhas da raiz à ponta) e o que está sendo montado.
        let rig = PuppetRigInfo(raw: model.puppetRig(puppet.layer, effect: puppet.effect))
        func pinAt(_ index: Int) -> CGPoint? {
            var j = 0
            while j + PuppetStageState.pinFloats <= pins.count {
                if Int(pins[j]) == index { return screen(pins[j + 1], pins[j + 2], fit, origin) }
                j += PuppetStageState.pinFloats
            }
            return nil
        }
        func chainLine(_ list: [Int], _ color: Color) {
            let pts = list.compactMap { pinAt($0) }
            guard pts.count >= 2 else { return }
            var line = Path()
            line.move(to: pts[0])
            for p in pts.dropFirst() { line.addLine(to: p) }
            context.stroke(line, with: .color(StageInk.outlineUnder), lineWidth: 5)
            context.stroke(line, with: .color(color), lineWidth: 2.5)
        }
        for c in rig.chains() { chainLine(rig.chainPins(c), c == puppet.chain && puppet.tab == 2 ? AureaColors.keyframe : AureaColors.keyframe.opacity(0.7)) }
        if let picking = puppet.picking { chainLine(picking, pinYellow) }
        var k = 0
        while k + PuppetStageState.pinFloats <= pins.count {
            let o = screen(pins[k + 1], pins[k + 2], fit, origin)
            let chosen = Int(pins[k]) == puppet.selected
            let r: CGFloat = 7
            context.fill(Path(ellipseIn: CGRect(x: o.x - r - 2, y: o.y - r - 2, width: 2 * r + 4, height: 2 * r + 4)), with: .color(StageInk.outlineUnder))
            if chosen {
                context.fill(Path(ellipseIn: CGRect(x: o.x - r, y: o.y - r, width: 2 * r, height: 2 * r)), with: .color(pinYellow))
            } else {
                context.stroke(Path(ellipseIn: CGRect(x: o.x - r + 1, y: o.y - r + 1, width: 2 * r - 2, height: 2 * r - 2)), with: .color(pinYellow), lineWidth: 2.5)
            }
            // 0.4.5: pino do grupo = miolo azul; o pivô (escolhido com grupo) = cruz.
            let index = Int(pins[k])
            if index < 31 && (group >> Int32(index)) & 1 == 1 {
                context.fill(Path(ellipseIn: CGRect(x: o.x - 3.5, y: o.y - 3.5, width: 7, height: 7)), with: .color(pinGroup))
            }
            if chosen && group != 0 {
                var cross = Path()
                cross.move(to: CGPoint(x: o.x - 4, y: o.y)); cross.addLine(to: CGPoint(x: o.x + 4, y: o.y))
                cross.move(to: CGPoint(x: o.x, y: o.y - 4)); cross.addLine(to: CGPoint(x: o.x, y: o.y + 4))
                context.stroke(cross, with: .color(StageInk.outlineUnder), lineWidth: 2)
            }
            if pins[k + 3] > 0.5 {   // key do pino no cabeçote
                context.stroke(Path(ellipseIn: CGRect(x: o.x - r - 5, y: o.y - r - 5, width: 2 * r + 10, height: 2 * r + 10)), with: .color(pinYellow), lineWidth: 1.5)
            }
            // 1.1.6: marca do tipo (goma = quadrado, dobra = arco, sobreposição = losango) e a ordem na montagem.
            switch rig.pinType(index) {
            case PuppetRigOp.pinStarch:
                context.fill(Path(CGRect(x: o.x - 3, y: o.y - 3, width: 6, height: 6)), with: .color(StageInk.outlineUnder))
            case PuppetRigOp.pinBend:
                var arc = Path()
                arc.addArc(center: o, radius: r + 3, startAngle: .degrees(-90), endAngle: .degrees(180), clockwise: false)
                context.stroke(arc, with: .color(StageInk.outlineUnder), lineWidth: 2)
            case PuppetRigOp.pinOverlap:
                var d = Path()
                d.move(to: CGPoint(x: o.x, y: o.y - 3.5)); d.addLine(to: CGPoint(x: o.x + 3.5, y: o.y))
                d.addLine(to: CGPoint(x: o.x, y: o.y + 3.5)); d.addLine(to: CGPoint(x: o.x - 3.5, y: o.y)); d.closeSubpath()
                context.fill(d, with: .color(StageInk.outlineUnder))
            default: break
            }
            if let order = puppet.picking?.firstIndex(of: index) {
                let rr = 3 + CGFloat(order) * 0.6
                context.fill(Path(ellipseIn: CGRect(x: o.x - rr, y: o.y - rr, width: 2 * rr, height: 2 * rr)), with: .color(AureaColors.keyframe))
            }
            k += PuppetStageState.pinFloats
        }
        // Anel de girar o grupo em volta do pivô.
        if group != 0, let o = pivotScreen(pins, fit, origin) {
            let rr = PuppetStageState.ringRadius
            let ring = Path(ellipseIn: CGRect(x: o.x - rr, y: o.y - rr, width: 2 * rr, height: 2 * rr))
            context.stroke(ring, with: .color(StageInk.outlineUnder), lineWidth: 4)
            context.stroke(ring, with: .color(pinGroup), lineWidth: 2)
        }
    }

    /// Onde o pivô (o pino escolhido) está na tela, ou nil.
    private func pivotScreen(_ pins: [Float], _ fit: CGFloat, _ origin: CGPoint) -> CGPoint? {
        var k = 0
        while k + PuppetStageState.pinFloats <= pins.count {
            if Int(pins[k]) == puppet.selected { return screen(pins[k + 1], pins[k + 2], fit, origin) }
            k += PuppetStageState.pinFloats
        }
        return nil
    }

    /// Pinos sob o dedo (índices do motor), do mais perto ao mais longe.
    private func pickAll(_ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> [Int] {
        let pins = model.puppetPins(puppet.layer, effect: puppet.effect)
        var found: [(CGFloat, Int)] = []
        var k = 0
        while k + PuppetStageState.pinFloats <= pins.count {
            let q = screen(pins[k + 1], pins[k + 2], fit, origin)
            let d = hypot(p.x - q.x, p.y - q.y)
            if d < PuppetStageState.pinReach { found.append((d, Int(pins[k]))) }
            k += PuppetStageState.pinFloats
        }
        return found.sorted { $0.0 < $1.0 }.map(\.1)
    }

    private func uv(_ p: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> (Float, Float)? {
        guard fit > 0, let c = corners() else { return nil }
        return puppetToUv(c, Float((p.x - origin.x) / fit), Float((p.y - origin.y) / fit))
    }

    private func changed(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        // 1.1.6: montando um balanço — o toque só escolhe pinos (no fim do toque).
        if puppet.picking != nil {
            if !started { started = true; hits = pickAll(v.startLocation, fit, origin); hit = -1; moved = false; sent = false; removed = false }
            return
        }
        if !started {
            started = true
            moved = false
            sent = false
            removed = false
            ringDrag = false
            hits = pickAll(v.startLocation, fit, origin)
            hold?.cancel()
            // 0.4.5: o anel em volta do pivô (fora dos pinos) gira o grupo.
            if hits.isEmpty, puppet.ringMask() != 0,
               let o = pivotScreen(model.puppetPins(puppet.layer, effect: puppet.effect), fit, origin),
               abs(hypot(v.startLocation.x - o.x, v.startLocation.y - o.y) - PuppetStageState.ringRadius) < PuppetStageState.ringReach {
                ringDrag = true
                last = v.startLocation
                hit = -1
                return
            }
            // Pino escolhido entre os candidatos fica (o arrasto leva ele); senão, o mais perto.
            keepCurrent = puppet.selected >= 0 && hits.contains(puppet.selected)
            hit = keepCurrent ? puppet.selected : (hits.first ?? -1)
            if hit >= 0 && !puppet.posing {
                // Segurar parado sobre o pino (0,5 s) apaga.
                let pin = hit
                hold = Task { @MainActor in
                    try? await Task.sleep(nanoseconds: 500_000_000)
                    guard !Task.isCancelled, started, !moved else { return }
                    removed = true
                    model.puppetRemovePin(puppet.layer, effect: puppet.effect, pin: Int32(pin))
                    if puppet.selected == pin { puppet.selected = -1 }
                    if pin < 31 { puppet.group &= ~(Int32(1) << Int32(pin)) }
                    puppet.revision += 1
                }
            }
        }
        if removed { return }
        if !moved && hypot(v.translation.width, v.translation.height) < 6 { return }
        moved = true
        hold?.cancel()
        if ringDrag {
            guard v.location != last, let a = uv(last, fit, origin), let b = uv(v.location, fit, origin) else { return }
            if model.puppetRotatePins(puppet.layer, effect: puppet.effect, pivot: Int32(puppet.selected), mask: puppet.ringMask(),
                                      u0: a.0, v0: a.1, u1: b.0, v1: b.1, continuing: sent) {
                sent = true
                puppet.revision += 1
            }
            last = v.location
            return
        }
        guard hit >= 0, let q = uv(v.location, fit, origin) else { return }
        if puppet.posing && puppet.param >= 0 {
            // "Editar pose": o arrasto grava onde o pino fica neste valor do parâmetro.
            let r = model.puppetRigEdit(puppet.layer, effect: puppet.effect, op: PuppetRigOp.poseMovePin, a: Int32(puppet.param),
                                        b: Int32(hit), values: [q.0, q.1], continuing: sent)
            if r == -3 { puppet.posing = false; removed = true; model.toast = AureaText.t("puppet_param_extreme"); return }
            if r >= 0 { sent = true; puppet.revision += 1 }
            return
        }
        if model.puppetMovePin(puppet.layer, effect: puppet.effect, pin: Int32(hit), u: q.0, v: q.1, continuing: sent) {
            puppet.revision += 1
        }
        sent = true
    }

    private func ended(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        defer { started = false; hold?.cancel(); hold = nil; ringDrag = false }
        if let list = puppet.picking {
            let pick = (started ? hits : pickAll(v.startLocation, fit, origin)).first
            if let pick { puppet.picking = list.contains(pick) ? list.filter { $0 != pick } : (list.count < 8 ? list + [pick] : list) }
            puppet.revision += 1
            return
        }
        if removed { return }
        if ringDrag {
            if sent { puppet.revision += 1; model.refreshModel(force: true) }
            return
        }
        if !started {
            hits = pickAll(v.startLocation, fit, origin)
            keepCurrent = puppet.selected >= 0 && hits.contains(puppet.selected)
            hit = keepCurrent ? puppet.selected : (hits.first ?? -1)
            moved = false; sent = false
        }
        if sent {
            puppet.selected = hit
            puppet.revision += 1
            model.refreshModel(force: true)
            return
        }
        guard !moved else { return }
        if hit >= 0 {
            if puppet.grouping {
                // Grupo: tocar põe/tira o pino (o pivô não entra; sem pivô, o primeiro tocado vira o pivô).
                if puppet.selected < 0 { puppet.selected = hit }
                else if hit != puppet.selected && hit < 31 { puppet.group ^= Int32(1) << Int32(hit) }
                puppet.revision += 1
                return
            }
            // Tocar de novo em pinos sobrepostos passa para o próximo debaixo do dedo.
            if keepCurrent && hits.count > 1, let i = hits.firstIndex(of: hit) { puppet.selected = hits[(i + 1) % hits.count] }
            else { puppet.selected = hit }
            return
        }
        if puppet.grouping || puppet.posing { return }   // no modo Grupo ou de pose, tocar fora não cria pino
        // Toque fora de pino, em cima da camada: pino novo.
        guard let q = uv(v.startLocation, fit, origin) else { return }
        guard q.0 >= -0.02, q.0 <= 1.02, q.1 >= -0.02, q.1 <= 1.02 else { puppet.selected = -1; return }
        let pin = model.puppetAddPin(puppet.layer, effect: puppet.effect, u: q.0, v: q.1)
        if pin >= 0 { puppet.selected = Int(pin); puppet.revision += 1 }
    }
}

/// Ferramentas do Fantoche no cartão do efeito: "Editar pinos" liga o modo de
/// pinos no palco; "Concluir" sai. Fechar o cartão também sai.
@MainActor struct PuppetCardTools: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var puppet = PuppetStageState.shared
    let effectId: UInt32
    @State private var rigTask: Task<Void, Never>?
    private var id32: Int32 { Int32(truncatingIfNeeded: effectId) }

    var body: some View {
        let editing = puppet.editing && puppet.effect == id32 && puppet.layer == model.primarySelection
        let label = AureaText.t(editing ? "puppet_done" : "puppet_edit_pins")
        VStack(alignment: .leading, spacing: 6) {
            if let layer = model.selectedLayer, layer.kind == 2, !layer.locked,
               model.puppetPins(layer.id, effect: id32).isEmpty {
                let title = rigTask == nil ? AureaText.t("autorig2d_parts") + " · " + AureaText.t("hyper_title")
                    : AureaText.t("autorig2d_busy")
                Button(title) {
                    autoRig(layer: layer.id, parts: true)
                }
                .disabled(rigTask != nil)
                .accessibilityIdentifier("fx.puppet.autoRigParts")
                .frame(minHeight: 44)
                Button(AureaText.t("autorig2d_pins")) { autoRig(layer: layer.id, parts: false) }
                .disabled(rigTask != nil)
                .accessibilityIdentifier("fx.puppet.autoRigImage")
                .frame(minHeight: 44)
            }
            // Rig 2D de rosto: parâmetros de rosto (virar, piscar, boca...) na mesma camada (FaceRigStage.swift).
            if let layer = model.selectedLayer, layer.kind == 2, !layer.locked {
                Button(AureaText.t("fx_name_face_rig") + " · " + AureaText.t("hyper_title")) { model.addFaceRig() }
                .disabled(rigTask != nil)
                .accessibilityIdentifier("fx.puppet.faceRig")
                .frame(minHeight: 44)
            }
            Text(AureaText.t("puppet_hint"))
                .font(.system(size: 11.5))
                .foregroundStyle(AureaColors.muted)
                .fixedSize(horizontal: false, vertical: true)
            Button {
                guard let layer = model.primarySelection else { return }
                if puppet.effect != id32 || puppet.layer != layer { puppet.open(layer, id32) }
                puppet.editing = !editing
                if !puppet.editing { puppet.selected = -1 }
            } label: {
                Text(label)
                    .font(.system(size: 12, weight: .semibold))
                    .foregroundStyle(editing ? Color.black : AureaColors.text)
                    .padding(.horizontal, 12)
                    .frame(minHeight: 36)
                    .background(RoundedRectangle(cornerRadius: 8).fill(editing ? AureaColors.accent : AureaColors.chip))
            }
            .buttonStyle(.plain)
            .accessibilityLabel(label)
            .accessibilityIdentifier("fx.puppet.edit")
            // 0.4.5: girar um grupo de pinos em volta do pino escolhido (o pivô).
            if editing {
                HStack(spacing: 6) {
                    groupChip(AureaText.t("puppet_group"), on: puppet.grouping) { puppet.grouping.toggle() }
                        .accessibilityIdentifier("fx.puppet.group")
                    if puppet.group != 0 {
                        groupChip(AureaText.t("puppet_group_clear"), on: false) { puppet.group = 0; puppet.revision += 1 }
                    }
                }
                if puppet.grouping || puppet.group != 0 {
                    Text(AureaText.t("puppet_group_hint"))
                        .font(.system(size: 11.5))
                        .foregroundStyle(AureaColors.muted)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            // 1.1.6: tipos de pino, malha, balanço e parâmetros do rig.
            if let layer = model.primarySelection {
                PuppetRigTools(layer: layer, effect: id32, editing: editing, locked: model.selectedLayer?.locked == true)
                    .onAppear { if puppet.effect != id32 || puppet.layer != layer { puppet.open(layer, id32) } }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.bottom, 6)
        .onDisappear { rigTask?.cancel() }
    }

    private func autoRig(layer: Int64, parts: Bool) {
        guard model.requireHyperSubscription() else { return }
        let path = model.layerSourcePath(layer)
        guard !path.isEmpty else { return }
        let project = model.projectGeneration
        let effect = id32
        model.pause()
        rigTask = Task {
            defer { rigTask = nil }
            // Funções locais não herdam o isolamento da Task: leem o modelo na main.
            @MainActor func current() -> Bool {
                !Task.isCancelled && model.projectGeneration == project && model.primarySelection == layer &&
                    model.layerSourcePath(layer) == path && puppet.layer == layer && puppet.effect == effect
            }
            let bytes = (2 + 33 * 4) * MemoryLayout<Float>.size
            @MainActor func apply(_ pose: Data?) async -> Int32 {
                guard let pose, pose.count >= bytes else { return -1 }
                let engine = model.engine
                let landmarks = Data(pose.prefix(bytes))
                if parts {
                    return await Task.detached {
                        engine.puppetAutoRigImage(layer, effect: effect, pose: landmarks, parts: true)
                    }.value
                }
                return engine.puppetAutoRigImage(layer, effect: effect, pose: landmarks, parts: false)
            }
            var illustrated: String?
            #if DEBUG
            if let directory = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first {
                let prefix = directory.appendingPathComponent("models/pose/humanart-tiny").path
                if FileManager.default.fileExists(atPath: prefix + ".param") &&
                    FileManager.default.fileExists(atPath: prefix + ".bin") { illustrated = prefix }
            }
            #endif
            let firstModel = parts ? illustrated : nil
            let detected = await Task.detached {
                HeadbopCardTools.detectPhoto(path, rigOnly: true, illustratedModel: firstModel)?.0
            }.value
            guard current(), model.requireHyperSubscription() else { return }
            var count = await apply(detected)
            if count == -1, let illustrated {
                let fallback = await Task.detached {
                    HeadbopCardTools.detectPhoto(path, rigOnly: true, illustratedModel: parts ? nil : illustrated)?.0
                }.value
                guard current(), model.requireHyperSubscription() else { return }
                count = await apply(fallback)
            }
            guard model.projectGeneration == project else { return }
            if count > 0 {
                if parts { model.toast = AureaText.t("autorig2d_parts_created") }
                else { puppet.editing = true }
                puppet.revision += 1
                model.refreshModel(force: true)
            } else {
                let message = count == -3 ? "autorig2d_parts_incompatible" : count == -2 ? "autorig2d_existing" : "autorig2d_no_pose"
                model.toast = AureaText.t(message)
            }
        }
    }

    private func groupChip(_ label: String, on: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.system(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? [.isSelected] : [])
    }
}


// =============================================================================
// 1.1.6 — rig do Fantoche no cartão: tipos de pino, malha, balanço e
// parâmetros. Port de editor/PuppetRigTools.kt; o motor guarda e resolve tudo
// (Engine::query_puppet_rig / puppet_rig_edit), aqui só os controles.
// =============================================================================
enum PuppetRigOp {
    // Engine.hpp: kPuppetRigHeader / PinFloats / ChainFloats / ParamFloats.
    static let header = 8, pin = 7, chain = 23, param = 6
    static let maxChains = 6, maxParams = 8
    // Engine::PuppetRigOp.
    static let setPinType: Int32 = 0, setPinAngle: Int32 = 1, setPinShape: Int32 = 2
    static let addChain: Int32 = 3, deleteChain: Int32 = 4, setChainField: Int32 = 5, applyPreset: Int32 = 6
    static let addParam: Int32 = 7, deleteParam: Int32 = 8, setParamValue: Int32 = 9, setParamRange: Int32 = 10
    static let clearPose: Int32 = 11, poseMovePin: Int32 = 12, toggleParamKey: Int32 = 13, setMesh: Int32 = 14
    // Puppet.hpp: tipos de pino e campos da cadeia (a régua j da consulta = campo 4 + j).
    static let pinPosition = 0, pinStarch = 1, pinBend = 2, pinOverlap = 3
    static let fieldSeed: Int32 = 13, fieldAuto: Int32 = 14, fieldLockRoot: Int32 = 15
    /// Parâmetros do efeito (Puppet.hpp): posição do pino (bancos 0..15 e 16..31), ângulo e valor do parâmetro.
    static func pinPositionParam(_ pin: Int) -> Int { pin < 16 ? 5 + pin * 3 : 77 + (pin - 16) * 3 }
    static func pinAngleParam(_ pin: Int) -> Int { 124 + pin * 3 }
    static func rigValueParam(_ p: Int) -> Int { 321 + p * 2 }
}

/// Leitura da consulta do motor (layout no Engine.hpp).
struct PuppetRigInfo {
    let raw: [Float]
    var ok: Bool { raw.count >= PuppetRigOp.header && raw[0] > 0.5 }
    var pins: Int { ok ? Int(raw[1]) : 0 }
    var triangles: Float { ok ? raw[4] : 0 }
    var expansion: Float { ok ? raw[5] : 0 }
    var rigidity: Float { ok ? raw[6] : 0 }
    private var chainBase: Int { PuppetRigOp.header + pins * PuppetRigOp.pin }
    private var paramBase: Int { chainBase + PuppetRigOp.maxChains * PuppetRigOp.chain }

    func pinRow(_ pin: Int) -> Int? {
        guard ok else { return nil }
        for k in 0..<pins {
            let o = PuppetRigOp.header + k * PuppetRigOp.pin
            if o + PuppetRigOp.pin <= raw.count && Int(raw[o]) == pin { return o }
        }
        return nil
    }
    func pinType(_ pin: Int) -> Int { pinRow(pin).map { Int(raw[$0 + 1]) } ?? 0 }
    func pinAngle(_ pin: Int) -> Float { pinRow(pin).map { raw[$0 + 2] } ?? 0 }
    func pinAmount(_ pin: Int) -> Float { pinRow(pin).map { raw[$0 + 3] } ?? 0 }
    func pinReach(_ pin: Int) -> Float { pinRow(pin).map { raw[$0 + 4] } ?? 0 }
    func pinAngleKeyHere(_ pin: Int) -> Bool { pinRow(pin).map { raw[$0 + 6] >= 99.5 } ?? false }
    func bendPins() -> Set<Int> {
        var out = Set<Int>()
        for k in 0..<pins {
            let o = PuppetRigOp.header + k * PuppetRigOp.pin
            if o + PuppetRigOp.pin <= raw.count && Int(raw[o + 1]) == PuppetRigOp.pinBend { out.insert(Int(raw[o])) }
        }
        return out
    }
    private func chainRow(_ c: Int) -> Int { chainBase + c * PuppetRigOp.chain }
    func chainOn(_ c: Int) -> Bool { ok && chainRow(c) + PuppetRigOp.chain <= raw.count && raw[chainRow(c)] > 0.5 }
    func chainPins(_ c: Int) -> [Int] {
        guard chainOn(c) else { return [] }
        let n = max(0, min(8, Int(raw[chainRow(c) + 1])))
        return (0..<n).map { Int(raw[chainRow(c) + 3 + $0]) }.filter { $0 >= 0 }
    }
    func chainPreset(_ c: Int) -> Int { chainOn(c) ? Int(raw[chainRow(c) + 2]) : 0 }
    func chainField(_ c: Int, _ field: Int32) -> Float { chainOn(c) ? raw[chainRow(c) + 11 + Int(field) - 4] : 0 }
    func chains() -> [Int] { (0..<PuppetRigOp.maxChains).filter { chainOn($0) } }
    private func paramRow(_ p: Int) -> Int { paramBase + p * PuppetRigOp.param }
    func paramUsed(_ p: Int) -> Bool { ok && paramRow(p) + PuppetRigOp.param <= raw.count && raw[paramRow(p)] > 0.5 }
    func paramSymmetric(_ p: Int) -> Bool { paramUsed(p) && raw[paramRow(p) + 1] > 0.5 }
    func paramValue(_ p: Int) -> Float { paramUsed(p) ? raw[paramRow(p) + 2] : 0 }
    func paramKeyHere(_ p: Int) -> Bool { paramUsed(p) && raw[paramRow(p) + 3] > 0.5 }
    func paramAnimated(_ p: Int) -> Bool { paramUsed(p) && raw[paramRow(p) + 4] > 0.5 }
    func params() -> [Int] { (0..<PuppetRigOp.maxParams).filter { paramUsed($0) } }
}

/// Uma régua do rig: rótulo + valor (+ losango de keyframe) e a régua do app.
/// `onValue(v, continuing)`: o primeiro passo do gesto abre um passo de desfazer.
private struct RigSliderRow: View {
    let label: String
    let value: Float
    let min: Float
    let max: Float
    var digits = 0
    let identifier: String
    var look: KeyframeLook = .none
    var enabled = true
    var onKey: (() -> Void)? = nil
    let onValue: (Float, Bool) -> Void
    let onEnd: () -> Void
    @State private var sent = false

    private var text: String { digits == 0 ? String(Int(value.rounded())) : String(format: "%.\(digits)f", value) }

    var body: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: 6) {
                Text(label).font(.system(size: 12.5, weight: .semibold)).foregroundStyle(AureaColors.text)
                Spacer(minLength: 0)
                Text(text).font(.system(size: 12, design: .monospaced)).foregroundStyle(AureaColors.muted)
                if let onKey {
                    Button(action: onKey) { KeyframeDiamondIcon(look: look, enabled: enabled).frame(minWidth: 44, minHeight: ParamRowDims.labelH) }
                        .buttonStyle(.plain)
                        .frame(minWidth: 44, minHeight: 44)
                        .accessibilityLabel(AureaText.t("puppet_param_key"))
                        .accessibilityAddTraits(look == .keyHere ? [.isSelected] : [])
                        .accessibilityIdentifier(identifier + ".key")
                }
            }
            AureaSlider(value: value, min: min, max: max, enabled: enabled, identifier: identifier,
                        accessibilityLabel: label, accessibilityValue: text,
                        onBegin: { sent = false },
                        onValue: { v in onValue(v, sent); sent = true },
                        onEnd: { if sent { onEnd() }; sent = false })
        }
        .padding(.vertical, 2)
    }
}

private struct RigToggleRow: View {
    let label: String
    let on: Bool
    let identifier: String
    let onChange: (Bool) -> Void
    var body: some View {
        HStack {
            Text(label).font(.system(size: 14, weight: .semibold)).foregroundStyle(AureaColors.text)
            Spacer(minLength: 0)
            AureaToggle(checked: on, onCheckedChange: onChange)
        }
        .frame(minHeight: 44)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier)
    }
}

private struct RigChip: View {
    let label: String
    let on: Bool
    let identifier: String
    let action: () -> Void
    var body: some View {
        Button(action: action) {
            Text(label).font(.system(size: 12)).foregroundStyle(on ? AureaColors.accent : AureaColors.text).lineLimit(1)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(on ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 8))
                .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? [.isSelected] : [])
        .accessibilityIdentifier(identifier)
    }
}

private func rigHint(_ key: String, _ args: CVarArg...) -> some View {
    Text(args.isEmpty ? AureaText.t(key) : AureaText.format(AureaText.t(key), args))
        .font(.system(size: 11.5))
        .foregroundStyle(AureaColors.muted)
        .fixedSize(horizontal: false, vertical: true)
}

/// As quatro abas do rig: Pinos, Malha, Balanço e Parâmetros.
@MainActor struct PuppetRigTools: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var puppet = PuppetStageState.shared
    let layer: Int64
    let effect: Int32
    let editing: Bool
    let locked: Bool
    @State private var renaming = false
    @State private var newName = ""

    var body: some View {
        let _ = puppet.revision
        let _ = model.status.playhead
        let rig = PuppetRigInfo(raw: model.puppetRig(layer, effect: effect))
        if rig.ok {
            let _ = { puppet.bendPins = rig.bendPins() }()
            VStack(alignment: .leading, spacing: 6) {
                let tabs = ["puppet_tab_pins", "puppet_tab_mesh", "puppet_tab_sway", "puppet_tab_params"].map { AureaText.t($0) }
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 6) {
                        ForEach(Array(tabs.enumerated()), id: \.offset) { i, title in
                            RigChip(label: title, on: puppet.tab == i, identifier: "fx.puppet.tab.\(i)") {
                                puppet.tab = i
                                if i != 2 { puppet.picking = nil }
                                if i != 3 { puppet.posing = false }
                            }
                        }
                    }
                }
                switch puppet.tab {
                case 0: pinTab(rig)
                case 1: meshTab(rig)
                case 2: swayTab(rig)
                default: paramTab(rig)
                }
            }
            .alert(AureaText.t("puppet_param_rename"), isPresented: $renaming) {
                TextField(AureaText.t("puppet_param_rename"), text: $newName)
                    .accessibilityIdentifier("fx.puppet.paramName")
                Button(AureaText.t("common_save")) {
                    if puppet.param >= 0 { model.puppetRigRename(layer, effect: effect, param: Int32(puppet.param), name: String(newName.prefix(64))) }
                    puppet.revision += 1
                }
                Button(AureaText.t("common_cancel"), role: .cancel) {}
            }
        }
    }

    private func edit(_ op: Int32, _ a: Int, _ b: Int = 0, _ values: [Float] = [], _ continuing: Bool = false) -> Int32 {
        let r = model.puppetRigEdit(layer, effect: effect, op: op, a: Int32(a), b: Int32(b), values: values, continuing: continuing)
        if r >= 0 { puppet.revision += 1 }
        return r
    }
    private func end() { puppet.revision += 1; model.refreshModel(force: true) }

    @ViewBuilder private func pinTab(_ rig: PuppetRigInfo) -> some View {
        let pin = puppet.selected
        if pin < 0 || rig.pinRow(pin) == nil {
            rigHint("puppet_pin_hint")
        } else {
            let type = rig.pinType(pin)
            let names = ["puppet_pin_position", "puppet_pin_starch", "puppet_pin_bend", "puppet_pin_overlap"]
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(0..<4, id: \.self) { t in
                        RigChip(label: AureaText.t(names[t]), on: type == t, identifier: "fx.puppet.pinType.\(t)") {
                            if !locked { _ = edit(PuppetRigOp.setPinType, pin, 0, [Float(t)]) }
                        }
                    }
                }
            }
            rigHint("puppet_pin_types_hint")
            if type == PuppetRigOp.pinStarch || type == PuppetRigOp.pinOverlap {
                let overlap = type == PuppetRigOp.pinOverlap
                RigSliderRow(label: AureaText.t(overlap ? "puppet_pin_front" : "puppet_pin_amount"), value: rig.pinAmount(pin),
                             min: overlap ? -100 : 0, max: 100, identifier: "fx.puppet.pinAmount", enabled: !locked,
                             onValue: { v, c in _ = edit(PuppetRigOp.setPinShape, pin, 0, [v, .nan], c) }, onEnd: end)
            }
            if type == PuppetRigOp.pinBend {
                RigSliderRow(label: AureaText.t("puppet_pin_angle"), value: rig.pinAngle(pin), min: -180, max: 180,
                             identifier: "fx.puppet.pinAngle", look: rig.pinAngleKeyHere(pin) ? .keyHere : .none, enabled: !locked,
                             onValue: { v, c in _ = edit(PuppetRigOp.setPinAngle, pin, -1, [v], c) }, onEnd: end)
            }
            if type != PuppetRigOp.pinPosition {
                RigSliderRow(label: AureaText.t("puppet_pin_reach"), value: rig.pinReach(pin) * 100, min: 1, max: 100,
                             identifier: "fx.puppet.pinReach", enabled: !locked,
                             onValue: { v, c in _ = edit(PuppetRigOp.setPinShape, pin, 0, [.nan, v / 100], c) }, onEnd: end)
            }
        }
    }

    @ViewBuilder private func meshTab(_ rig: PuppetRigInfo) -> some View {
        RigSliderRow(label: AureaText.t("puppet_mesh_triangles"), value: rig.triangles, min: 20, max: 1500,
                     identifier: "fx.puppet.triangles", enabled: !locked,
                     onValue: { v, c in _ = edit(PuppetRigOp.setMesh, 0, 0, [v, .nan, .nan], c) }, onEnd: end)
        RigSliderRow(label: AureaText.t("puppet_mesh_expansion"), value: rig.expansion, min: 0, max: 100,
                     identifier: "fx.puppet.expansion", enabled: !locked,
                     onValue: { v, c in _ = edit(PuppetRigOp.setMesh, 0, 0, [.nan, v, .nan], c) }, onEnd: end)
        RigSliderRow(label: AureaText.t("puppet_mesh_rigidity"), value: rig.rigidity, min: 0, max: 100,
                     identifier: "fx.puppet.rigidity", enabled: !locked,
                     onValue: { v, c in _ = edit(PuppetRigOp.setMesh, 0, 0, [.nan, .nan, v], c) }, onEnd: end)
        RigToggleRow(label: AureaText.t("puppet_mesh_show"), on: puppet.showMesh, identifier: "fx.puppet.showMesh") {
            puppet.showMesh = $0
            puppet.revision += 1
        }
        rigHint("puppet_mesh_hint")
    }

    @ViewBuilder private func swayTab(_ rig: PuppetRigInfo) -> some View {
        let chains = rig.chains()
        if let picking = puppet.picking {
            rigHint("puppet_sway_pick_hint")
            rigHint("puppet_sway_picked", picking.count)
            HStack(spacing: 6) {
                RigChip(label: AureaText.t("puppet_sway_create"), on: picking.count >= 2, identifier: "fx.puppet.swayCreate") {
                    guard picking.count >= 2 else { model.toast = AureaText.t("puppet_sway_need_pins"); return }
                    let slot = edit(PuppetRigOp.addChain, 0, 0, picking.map { Float($0) })
                    if slot == -2 { model.toast = AureaText.t("puppet_sway_full") }
                    if slot >= 0 { puppet.chain = Int(slot) }
                    puppet.picking = nil
                }
                RigChip(label: AureaText.t("common_cancel"), on: false, identifier: "fx.puppet.swayCancel") { puppet.picking = nil }
            }
        } else {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(Array(chains.enumerated()), id: \.offset) { i, c in
                        RigChip(label: AureaText.t("puppet_sway_chain", i + 1), on: puppet.chain == c, identifier: "fx.puppet.sway.\(c)") {
                            puppet.chain = c
                        }
                    }
                    if !locked {
                        RigChip(label: AureaText.t("puppet_sway_add"), on: false, identifier: "fx.puppet.swayAdd") {
                            if rig.pins < 2 { model.toast = AureaText.t("puppet_sway_need_pins"); return }
                            if chains.count >= PuppetRigOp.maxChains { model.toast = AureaText.t("puppet_sway_full"); return }
                            if !editing { puppet.editing = true }
                            puppet.picking = []
                        }
                    }
                }
            }
            if let c = chains.contains(puppet.chain) ? puppet.chain : chains.first {
                swayControls(rig, c)
            } else {
                rigHint("puppet_sway_hint")
            }
        }
    }

    @ViewBuilder private func swayControls(_ rig: PuppetRigInfo, _ c: Int) -> some View {
        let presets: [(Int, String)] = [(1, "puppet_sway_light"), (2, "puppet_sway_medium"), (3, "puppet_sway_heavy")]
        HStack(spacing: 6) {
            ForEach(0..<presets.count, id: \.self) { i in
                let (preset, key) = presets[i]
                RigChip(label: AureaText.t(key), on: rig.chainPreset(c) == preset, identifier: "fx.puppet.preset.\(preset)") {
                    if !locked { puppet.chain = c; _ = edit(PuppetRigOp.applyPreset, c, preset) }
                }
            }
        }
        RigToggleRow(label: AureaText.t("puppet_sway_auto"), on: rig.chainField(c, PuppetRigOp.fieldAuto) > 0.5,
                     identifier: "fx.puppet.swayAuto") { on in
            if !locked { _ = edit(PuppetRigOp.setChainField, c, Int(PuppetRigOp.fieldAuto), [on ? 1 : 0]) }
        }
        RigToggleRow(label: AureaText.t("puppet_sway_lock_root"), on: rig.chainField(c, PuppetRigOp.fieldLockRoot) > 0.5,
                     identifier: "fx.puppet.swayLockRoot") { on in
            if !locked { _ = edit(PuppetRigOp.setChainField, c, Int(PuppetRigOp.fieldLockRoot), [on ? 1 : 0]) }
        }
        let rows: [(Int32, String, Float, Float, String)] = [
            (4, "puppet_sway_stiffness", 0, 100, "stiffness"), (5, "puppet_sway_damping", 0, 100, "damping"),
            (6, "puppet_sway_gravity", -100, 100, "gravity"), (7, "puppet_sway_wind", -100, 100, "wind"),
            (8, "puppet_sway_speed", 10, 400, "speed"), (9, "puppet_sway_strength", 0, 200, "strength"),
            (10, "puppet_sway_wave", 0, 100, "wave"), (11, "puppet_sway_tip_weight", 0, 100, "tipWeight"),
            (12, "puppet_sway_randomness", 0, 100, "randomness"), (PuppetRigOp.fieldSeed, "puppet_sway_seed", 0, 9999, "seed"),
        ]
        ForEach(0..<rows.count, id: \.self) { i in
            let (field, key, lo, hi, tag) = rows[i]
            RigSliderRow(label: AureaText.t(key), value: rig.chainField(c, field), min: lo, max: hi,
                         identifier: "fx.puppet.sway.\(tag)", enabled: !locked,
                         onValue: { v, cont in _ = edit(PuppetRigOp.setChainField, c, Int(field), [v], cont) }, onEnd: end)
        }
        rigHint("puppet_sway_hint")
        if !locked {
            RigChip(label: AureaText.t("puppet_sway_delete"), on: false, identifier: "fx.puppet.swayDelete") {
                _ = edit(PuppetRigOp.deleteChain, c)
                puppet.chain = -1
            }
        }
    }

    @ViewBuilder private func paramTab(_ rig: PuppetRigInfo) -> some View {
        let params = rig.params()
        let names = model.puppetRigNames(layer, effect: effect)
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(params, id: \.self) { p in
                    RigChip(label: p < names.count ? names[p] : "", on: puppet.param == p, identifier: "fx.puppet.param.\(p)") {
                        puppet.param = puppet.param == p ? -1 : p
                        puppet.posing = false
                    }
                }
                if !locked {
                    RigChip(label: AureaText.t("puppet_param_add"), on: false, identifier: "fx.puppet.paramAdd") {
                        if params.count >= PuppetRigOp.maxParams { model.toast = AureaText.t("puppet_param_full"); return }
                        let slot = edit(PuppetRigOp.addParam, 0, 1)
                        if slot == -2 { model.toast = AureaText.t("puppet_param_full") }
                        if slot >= 0 {
                            model.puppetRigRename(layer, effect: effect, param: slot, name: AureaText.t("puppet_param_name", params.count + 1))
                            puppet.param = Int(slot)
                        }
                    }
                }
            }
        }
        if params.contains(puppet.param) {
            paramControls(rig, puppet.param, puppet.param < names.count ? names[puppet.param] : "")
        } else {
            rigHint("puppet_param_hint")
        }
    }

    @ViewBuilder private func paramControls(_ rig: PuppetRigInfo, _ p: Int, _ name: String) -> some View {
        let symmetric = rig.paramSymmetric(p)
        let look: KeyframeLook = rig.paramKeyHere(p) ? .keyHere : rig.paramAnimated(p) ? .animated : .none
        RigSliderRow(label: name.isEmpty ? AureaText.t("puppet_param_value") : name, value: rig.paramValue(p),
                     min: symmetric ? -1 : 0, max: 1, digits: 2, identifier: "fx.puppet.paramValue", look: look, enabled: !locked,
                     onKey: { if !locked { _ = edit(PuppetRigOp.toggleParamKey, p) } },
                     onValue: { v, c in _ = edit(PuppetRigOp.setParamValue, p, 0, [v], c) }, onEnd: end)
        RigToggleRow(label: AureaText.t("puppet_param_symmetric"), on: symmetric, identifier: "fx.puppet.paramRange") { on in
            if !locked { _ = edit(PuppetRigOp.setParamRange, p, on ? 1 : 0) }
        }
        RigToggleRow(label: AureaText.t("puppet_param_pose"), on: puppet.posing, identifier: "fx.puppet.paramPose") { on in
            if on && abs(rig.paramValue(p)) < 0.05 { model.toast = AureaText.t("puppet_param_extreme"); return }
            puppet.posing = on && !locked
            if on && !editing { puppet.editing = true }
        }
        rigHint("puppet_param_hint")
        if !locked {
            HStack(spacing: 6) {
                RigChip(label: AureaText.t("puppet_param_rename"), on: false, identifier: "fx.puppet.paramRename") {
                    newName = name
                    renaming = true
                }
                RigChip(label: AureaText.t("puppet_param_clear"), on: false, identifier: "fx.puppet.paramClear") {
                    _ = edit(PuppetRigOp.clearPose, p)
                }
                RigChip(label: AureaText.t("puppet_param_delete"), on: false, identifier: "fx.puppet.paramDelete") {
                    _ = edit(PuppetRigOp.deleteParam, p)
                    puppet.param = -1
                    puppet.posing = false
                }
            }
        }
    }
}
