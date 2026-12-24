import SwiftUI
import UIKit

// =============================================================================
// AUREA LIVE2D, "CORRIGIR PARTES": o que a separação errou, a pessoa pinta. Escolhe a
// parte certa e passa o dedo por cima; o motor refaz só as partes tocadas e o que fica
// escondido atrás delas (Engine::character_parts_*). Aplicar é um passo de desfazer.
// Gêmeo Android: CharacterParts.kt e CharacterPartsPanel.kt.
// =============================================================================

enum CharacterPartTool: Int, CaseIterable {
    case brush, fill, pick
    var label: String { ["l2d_fix_brush", "l2d_fix_fill", "l2d_fix_pick"][rawValue] }
}

/// Uma parte que se pode pintar: o papel do motor (face_rig::PartRole) e o nome.
struct CharacterPartRole: Identifiable {
    let id: Int
    let label: String

    static let background = 0, fringe = 16
    /// PartEditor::kErase.
    static let erase = 255
    static let head = [CharacterPartRole(id: 16, label: "l2d_role_fringe"), .init(id: 17, label: "l2d_role_locks"), .init(id: 1, label: "l2d_role_back"),
                       .init(id: 19, label: "l2d_role_accessory"), .init(id: 18, label: "l2d_role_glasses"), .init(id: 4, label: "l2d_role_face"),
                       .init(id: 5, label: "l2d_role_ears"), .init(id: 14, label: "l2d_role_nose"), .init(id: 15, label: "l2d_part_mouth")]
    static let eyes = [CharacterPartRole(id: 8, label: "l2d_role_iris_l"), .init(id: 9, label: "l2d_role_iris_r"),
                       .init(id: 6, label: "l2d_role_white_l"), .init(id: 7, label: "l2d_role_white_r"),
                       .init(id: 10, label: "l2d_role_lash_l"), .init(id: 11, label: "l2d_role_lash_r"),
                       .init(id: 12, label: "l2d_brow_left"), .init(id: 13, label: "l2d_brow_right")]
    static let body = [CharacterPartRole(id: 2, label: "l2d_role_body"), .init(id: 3, label: "l2d_role_neck"),
                       .init(id: 20, label: "l2d_arm_left"), .init(id: 21, label: "l2d_arm_right"),
                       .init(id: 22, label: "l2d_leg_left"), .init(id: 23, label: "l2d_leg_right")]
    static let out = [CharacterPartRole(id: background, label: "l2d_role_background"), .init(id: erase, label: "l2d_role_erase")]

    /// Braço e perna precisam dos ossos, que nascem com o personagem: só os que já existem.
    static func offered(_ items: [CharacterPartRole], present: Int) -> [CharacterPartRole] {
        items.filter { (!(20...23).contains($0.id) && $0.id != background) || (present >> $0.id) & 1 != 0 }
    }
    static func label(_ role: Int) -> String { (head + eyes + body + out).first { $0.id == role }?.label ?? "l2d_role_erase" }
}

@MainActor final class CharacterPartsState: ObservableObject {
    /// O personagem aberto; nulo = fechado.
    @Published fileprivate(set) var layer: Int64?
    @Published var tool = CharacterPartTool.brush
    @Published fileprivate(set) var role = CharacterPartRole.fringe
    /// Raio em fração do lado maior da imagem.
    @Published var radius: Float = 0.02
    /// A tinta para no traço do desenho, sem vazar para a peça vizinha.
    @Published var snap = true
    @Published private(set) var steps = 0
    @Published private(set) var changed = false
    /// Bits das partes que o personagem tem.
    @Published private(set) var present = 0
    @Published private(set) var image: CGImage?
    private(set) var size = CGSize(width: 1, height: 1)

    // Uma fila só, fora da main: pintar e desenhar nunca disputam a trava do motor com o dedo.
    fileprivate let queue = DispatchQueue(label: "aurea.live2d.partes", qos: .userInteractive)
    fileprivate var working = false
    /// Desenho já pedido e ainda não feito: os traços seguintes entram nele.
    private var drawing = false
    private var redo = false
    nonisolated private static let viewSide = 1600.0

    fileprivate func run(_ engine: AureaEngine, _ work: @escaping (AureaEngine) -> Void) {
        queue.async { work(engine) }
        redraw(engine)
    }

    fileprivate func redraw(_ engine: AureaEngine) {
        if drawing { redo = true; return }
        drawing = true
        let role = role
        queue.async { [weak self] in
            let info = engine.characterPartsInfo().map(\.intValue)
            var shot: CGImage?
            if info.count >= 5 {
                let k = min(1, Self.viewSide / Double(max(info[0], info[1], 1)))
                let w = max(1, Int((Double(info[0]) * k).rounded())), h = max(1, Int((Double(info[1]) * k).rounded()))
                if let data = engine.characterPartsView(role: Int32(role), width: Int32(w), height: Int32(h)),
                   let provider = CGDataProvider(data: data as CFData) {
                    shot = CGImage(width: w, height: h, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: w * 4,
                                   space: CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB(),
                                   bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                                   provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
                }
            }
            let made = shot
            DispatchQueue.main.async {
                guard let self else { return }
                self.drawing = false
                if self.layer != nil, info.count >= 5, let made {
                    self.size = CGSize(width: info[0], height: info[1])
                    self.steps = info[2]
                    self.changed = info[3] != 0
                    self.present = info[4]
                    self.image = made
                }
                if self.redo { self.redo = false; if self.layer != nil { self.redraw(engine) } }
            }
        }
    }

    fileprivate func opened(_ target: Int64) {
        tool = .brush
        role = CharacterPartRole.fringe
        layer = target
    }

    fileprivate func reset() {
        layer = nil
        image = nil
        steps = 0
        changed = false
    }
}

extension AureaModel {
    func characterPartsOpen(_ layer: Int64) {
        let parts = characterParts
        guard parts.layer == nil, !parts.working, !importingMedia else { return }
        if status.playing != 0 { pause() }
        parts.working = true
        importingMedia = true
        operationMessage = AureaText.t("l2d_fix_opening")
        let native = engine
        parts.queue.async { [weak self] in
            let code = native.characterPartsOpen(layer)
            DispatchQueue.main.async {
                guard let self else { return }
                parts.working = false
                self.importingMedia = false
                guard code == 0 else { self.toast = AureaText.t("l2d_fix_failed"); return }
                parts.opened(layer)
                parts.redraw(native)
            }
        }
    }

    func characterPartsChoose(_ role: Int) {
        characterParts.role = role
        // Escolher uma parte é para pintar: "Identificar" já fez o papel dele.
        if characterParts.tool == .pick { characterParts.tool = .brush }
        characterParts.redraw(engine)
    }

    /// Um trecho do pincel, em frações da imagem; `phase` 0 = desceu, 1 = continua, 2 = soltou.
    func characterPartsStroke(_ from: CGPoint, _ to: CGPoint, phase: Int32) {
        let parts = characterParts
        let radius = parts.radius, role = Int32(parts.role), snap = parts.snap
        parts.run(engine) { _ = $0.characterPartsStroke(from: from, to: to, radius: radius, role: role, snap: snap, phase: phase) }
    }

    func characterPartsTap(_ at: CGPoint) {
        let parts = characterParts, native = engine
        if parts.tool == .fill {
            let role = Int32(parts.role)
            parts.run(native) { _ = $0.characterPartsFill(at, role: role) }
        } else {
            parts.queue.async { [weak self] in
                let found = Int(native.characterPartsRole(at: at))
                DispatchQueue.main.async { self?.characterPartsChoose(found) }
            }
        }
    }

    func characterPartsUndo() { characterParts.run(engine) { _ = $0.characterPartsUndo() } }

    /// Sai guardando o que foi pintado (um passo de desfazer no projeto).
    func characterPartsFinish() {
        let parts = characterParts, native = engine
        guard parts.layer != nil, !parts.working else { return }
        parts.working = true
        parts.queue.async { [weak self] in
            // Na mesma fila: o último traço já entrou.
            let info = native.characterPartsInfo().map(\.intValue)
            let dirty = info.count >= 5 && info[3] != 0
            DispatchQueue.main.async {
                guard let self else { return }
                guard dirty else { parts.working = false; self.characterPartsClose(); return }
                self.importingMedia = true
                self.operationMessage = AureaText.t("l2d_fix_saving")
                DispatchQueue.global(qos: .userInitiated).async {
                    let made = native.characterPartsApply()
                    DispatchQueue.main.async {
                        parts.working = false
                        self.importingMedia = false
                        // Falhou: a pintura continua aberta para tentar de novo.
                        guard made >= 0 else { self.toast = AureaText.t("l2d_fix_failed"); return }
                        self.characterPartsClose()
                        self.characterRevision += 1
                        self.refreshModel(force: true)
                        self.toast = AureaText.t("l2d_fix_done")
                    }
                }
            }
        }
    }

    /// Sai sem guardar.
    func characterPartsClose() {
        let native = engine
        characterParts.reset()
        characterParts.queue.async { native.characterPartsClose() }
    }
}

// MARK: - A tela de pintar

/// Por cima do palco: um dedo pinta, dois aproximam e arrastam.
@MainActor struct CharacterPartsStage: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var parts: CharacterPartsState
    @State private var zoom: CGFloat = 1
    @State private var pan = CGSize.zero
    @State private var finger: CGPoint?

    var body: some View {
        if let layer = parts.layer {
            GeometryReader { geo in
                let at = Self.place(geo.size, parts.size, zoom, pan)
                ZStack {
                    AureaColors.previewBackdrop
                    Canvas { context, size in draw(&context, size, at) }
                        .allowsHitTesting(false)
                    CharacterPartsTouch(brush: parts.tool == .brush,
                                        onMove: { finger = $0 },
                                        onStroke: { a, b, phase in model.characterPartsStroke(Self.unit(a, at), Self.unit(b, at), phase: phase) },
                                        onAbandon: { model.characterPartsUndo() },
                                        onTap: { model.characterPartsTap(Self.unit($0, at)) },
                                        onPinch: { scale, center, moved in pinch(scale, center, moved, geo.size) })
                }
            }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(AureaText.t("l2d_fix_canvas", AureaText.t(CharacterPartRole.label(parts.role))))
            .accessibilityIdentifier("live2d.corrigir.tela")
            // Painel trocado ou outra camada escolhida: guarda e sai, sem perder o que foi pintado.
            .onChange(of: model.panel == .character && model.primarySelection == layer) { here in if !here { model.characterPartsFinish() } }
            .onAppear { zoom = 1; pan = .zero; finger = nil }
        }
    }

    private static func place(_ box: CGSize, _ image: CGSize, _ zoom: CGFloat, _ pan: CGSize) -> CGRect {
        let fit = min(box.width / max(image.width, 1), box.height / max(image.height, 1)) * 0.96 * zoom
        let w = image.width * fit, h = image.height * fit
        return CGRect(x: box.width / 2 + pan.width - w / 2, y: box.height / 2 + pan.height - h / 2, width: w, height: h)
    }
    private static func unit(_ p: CGPoint, _ r: CGRect) -> CGPoint {
        CGPoint(x: (p.x - r.minX) / max(r.width, 1), y: (p.y - r.minY) / max(r.height, 1))
    }

    private func pinch(_ scale: CGFloat, _ center: CGPoint, _ moved: CGSize, _ box: CGSize) {
        let z = min(max(zoom * scale, 1), 12), k = z / zoom
        let cx = center.x - box.width / 2, cy = center.y - box.height / 2
        let next = CGSize(width: (pan.width - cx) * k + cx + moved.width, height: (pan.height - cy) * k + cy + moved.height)
        zoom = z
        let r = Self.place(box, parts.size, z, .zero)
        pan = z <= 1 ? .zero : CGSize(width: min(max(next.width, -r.width / 2), r.width / 2), height: min(max(next.height, -r.height / 2), r.height / 2))
    }

    private func draw(_ context: inout GraphicsContext, _ size: CGSize, _ at: CGRect) {
        guard let image = parts.image else { return }
        // Xadrez calmo: o que é transparente no desenho não se confunde com cor.
        let seen = at.intersection(CGRect(origin: .zero, size: size)), cell: CGFloat = 10
        guard !seen.isNull else { return }
        context.fill(Path(seen), with: .color(Color(red: 0x24 / 255, green: 0x26 / 255, blue: 0x2C / 255)))
        var squares = Path()
        for row in Int((seen.minY - at.minY) / cell)...Int((seen.maxY - at.minY) / cell) {
            for col in Int((seen.minX - at.minX) / cell)...Int((seen.maxX - at.minX) / cell) where (row + col) % 2 == 0 {
                squares.addRect(CGRect(x: at.minX + CGFloat(col) * cell, y: at.minY + CGFloat(row) * cell, width: cell, height: cell).intersection(seen))
            }
        }
        context.fill(squares, with: .color(Color(red: 0x2D / 255, green: 0x30 / 255, blue: 0x37 / 255)))
        context.draw(Image(decorative: image, scale: 1).interpolation(at.width > CGFloat(image.width) * 2 ? .none : .medium), in: at)
        if let finger {
            let r = max(2, CGFloat(parts.radius) * max(at.width, at.height))
            let ring = Path(ellipseIn: CGRect(x: finger.x - r, y: finger.y - r, width: 2 * r, height: 2 * r))
            context.stroke(ring, with: .color(.black.opacity(0.5)), lineWidth: 3.5)
            context.stroke(ring, with: .color(.white), lineWidth: 1.5)
        }
    }
}

/// Os toques da tela de pintar. Em UIKit: o segundo dedo precisa cancelar o traço do primeiro.
private struct CharacterPartsTouch: UIViewRepresentable {
    let brush: Bool
    let onMove: (CGPoint?) -> Void
    let onStroke: (CGPoint, CGPoint, Int32) -> Void
    let onAbandon: () -> Void
    let onTap: (CGPoint) -> Void
    let onPinch: (CGFloat, CGPoint, CGSize) -> Void

    func makeUIView(context: Context) -> Pad {
        let pad = Pad()
        pad.isMultipleTouchEnabled = true
        pad.backgroundColor = .clear
        pad.owner = self
        return pad
    }
    func updateUIView(_ pad: Pad, context: Context) { pad.owner = self }

    final class Pad: UIView {
        fileprivate var owner: CharacterPartsTouch?
        private var fingers: [UITouch] = []
        private var start = CGPoint.zero, last = CGPoint.zero
        private var painting = false, pinching = false

        override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent?) {
            let fresh = fingers.isEmpty
            fingers.append(contentsOf: touches)
            if fingers.count >= 2 {
                // O segundo dedo chegou: era zoom. O começo de traço que já saiu volta atrás.
                if painting { owner?.onStroke(last, last, 2); owner?.onAbandon(); painting = false }
                pinching = true
                owner?.onMove(nil)
            } else if fresh, let first = fingers.first {
                pinching = false
                start = first.location(in: self)
                last = start
                if owner?.brush == true { owner?.onMove(start) }
            }
        }
        override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent?) {
            guard let first = fingers.first else { return }
            if pinching {
                guard fingers.count >= 2 else { return }
                let a = first.location(in: self), b = fingers[1].location(in: self)
                let a0 = first.previousLocation(in: self), b0 = fingers[1].previousLocation(in: self)
                let before = max(hypot(a0.x - b0.x, a0.y - b0.y), 1), now = max(hypot(a.x - b.x, a.y - b.y), 1)
                let center = CGPoint(x: (a.x + b.x) / 2, y: (a.y + b.y) / 2)
                owner?.onPinch(now / before, center, CGSize(width: center.x - (a0.x + b0.x) / 2, height: center.y - (a0.y + b0.y) / 2))
                return
            }
            guard owner?.brush == true, touches.contains(first) else { return }
            for touch in event?.coalescedTouches(for: first) ?? [first] {
                let p = touch.location(in: self)
                if !painting {
                    guard hypot(p.x - start.x, p.y - start.y) > 3 else { continue }
                    painting = true
                    owner?.onStroke(start, p, 0)
                } else if p != last { owner?.onStroke(last, p, 1) }
                last = p
            }
            owner?.onMove(last)
        }
        override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent?) { lift(touches, cancelled: false) }
        override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent?) { lift(touches, cancelled: true) }

        private func lift(_ touches: Set<UITouch>, cancelled: Bool) {
            fingers.removeAll { touches.contains($0) }
            guard fingers.isEmpty else { return }
            if painting { owner?.onStroke(last, last, 2) }
            else if !pinching && !cancelled {
                if owner?.brush == true { owner?.onStroke(start, start, 0); owner?.onStroke(start, start, 2) } else { owner?.onTap(start) }
            }
            painting = false
            pinching = false
            owner?.onMove(nil)
        }
    }
}

// MARK: - O painel

@MainActor struct CharacterPartsPanel: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject var parts: CharacterPartsState

    var body: some View {
        PanelFrame(rail: PanelRail(onBack: { model.characterPartsFinish() }, supportsAnimation: false)) {
            VStack(alignment: .leading, spacing: 4) {
                HStack(spacing: 6) {
                    AmTile(glyph: CupertinoGlyph.ArrowUturnLeft, label: AureaText.t("common_undo"), tag: "live2d.corrigir.desfazer", locked: parts.steps == 0) {
                        model.characterPartsUndo()
                    }
                    AmTile(glyph: CupertinoGlyph.Xmark, label: AureaText.t("common_cancel"), tag: "live2d.corrigir.cancelar") { model.characterPartsClose() }
                    AmTile(glyph: CupertinoGlyph.CheckmarkAlt, label: AureaText.t("common_apply"), tag: "live2d.corrigir.aplicar", locked: !parts.changed) {
                        model.characterPartsFinish()
                    }
                }
                AmCard(AureaText.t("l2d_fix_tool"), id: "live2d.corrigir.ferramenta") {
                    Text(AureaText.t("l2d_fix_hint")).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                        .fixedSize(horizontal: false, vertical: true).kitInset()
                    AmChoiceRow(label: AureaText.t("l2d_fix_tool"), options: CharacterPartTool.allCases.map { AureaText.t($0.label) },
                                selected: parts.tool.rawValue, tag: "live2d.corrigir.ferramentas") { parts.tool = CharacterPartTool(rawValue: $0) ?? .brush }
                    if parts.tool == .brush {
                        NativePanelRuler(label: AureaText.t("l2d_fix_size"), value: parts.radius * 1000, step: 1, range: 2...120, decimals: 0, reset: 20,
                                         keypad: true, identifier: "live2d.corrigir.tamanho") { parts.radius = $0 / 1000 }
                        AmToggleRow(label: AureaText.t("l2d_fix_snap"), on: parts.snap, id: "live2d.corrigir.traco") { parts.snap = $0 }
                    }
                }
                card("l2d_pad_head", "cabeca", CharacterPartRole.head)
                card("l2d_copy_eyes", "olhos", CharacterPartRole.eyes)
                card("l2d_sway", "corpo", CharacterPartRole.body)
                roles(CharacterPartRole.out)
            }
            .padding(.top, 4).padding(.bottom, 10)
            .amParams(true)
        }
    }

    private func card(_ title: String, _ tag: String, _ items: [CharacterPartRole]) -> some View {
        AmCard(AureaText.t(title), id: "live2d.corrigir.\(tag)") { roles(items) }
    }

    private func roles(_ items: [CharacterPartRole]) -> some View {
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 6), count: 3), spacing: 0) {
            ForEach(CharacterPartRole.offered(items, present: parts.present)) { item in
                AmChip(label: AureaText.t(item.label), on: parts.role == item.id) { model.characterPartsChoose(item.id) }
                    .minimumScaleFactor(0.75)
                    .accessibilityIdentifier("live2d.papel.\(item.id)")
            }
        }
        .padding(.horizontal, 6)
    }
}
