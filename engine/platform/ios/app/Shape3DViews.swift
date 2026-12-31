import SwiftUI
import UIKit
import PhotosUI
import UniformTypeIdentifiers

// =============================================================================
// FORMAS 3D — port de state/Shape3DInfo.kt, editor/ShapePartStage.kt,
// editor/Shape3DIcons.kt e editor/panels/Shape3DSection.kt (Android).
//
//  - Adicionar: "Formas 3D" na aba 3D abre a grade das formas prontas.
//  - Painel 3D: as PARTES em fichas ("Tudo" = a forma inteira); cor e imagem
//    da galeria por parte, losango de keyframe, reset e réguas de posição,
//    giro e escala (o mesmo motor de keyframes: preview = export).
//  - Palco: com uma parte escolhida, tocar escolhe outra (vazio = forma
//    inteira), arrastar move a parte, pinça escala e gira. Um passo de
//    desfazer por gesto. Sem parte escolhida o palco fica limpo.
// Geometria, trilhas e imagens são do motor (Engine::add_shape3d e família).
// =============================================================================
@MainActor final class Shape3DState: ObservableObject {
    static let shared = Shape3DState()
    /// Floats por parte do `shape3DParts` (Engine::kShapePartFloats).
    static let partFloats = 14
    static let cloud = 19
    static let plane = 20
    static let names = ["shape3d_cube", "shape3d_sphere", "shape3d_cylinder", "shape3d_cone", "shape3d_pyramid",
                        "shape3d_torus", "shape3d_star", "shape3d_heart", "shape3d_capsule", "shape3d_diamond",
                        "shape3d_triangle_prism", "shape3d_pentagon_prism", "shape3d_hexagon_prism",
                        "shape3d_octagon_prism", "shape3d_decagon_prism", "shape3d_tetrahedron",
                        "shape3d_icosahedron", "shape3d_washer", "shape3d_arrow", "shape3d_cloud", "pbr_plane"]
    static var surfaceKinds: [Int] { names.indices.filter { $0 != cloud } }

    @Published var layer: Int64 = 0
    /// Parte escolhida (−1 = a forma inteira).
    @Published var part = -1
    @Published var revision = 0
    /// O arrasto em curso já abriu o passo de desfazer (o resto vai junto).
    var gestureSent = false

    func part(_ model: AureaModel) -> Int {
        guard model.selection.count == 1, let id = model.primarySelection, id == layer else { return -1 }
        return part
    }
    func choose(_ model: AureaModel, _ p: Int) {
        guard let id = model.primarySelection else { return }
        layer = id
        part = p
        revision += 1
    }
    /// O palco está no modo de parte (forma 3D escolhida, destravada, fora da cena 3D)?
    func active(_ model: AureaModel) -> Bool {
        guard part(model) >= 0, !model.sceneEditor, let l = model.selectedLayer, !l.locked else { return false }
        return !model.engine.shape3D(layer).isEmpty
    }

    /// Nome curto da parte (a mesma ordem das partes do motor).
    static func partLabel(kind: Int, part: Int) -> String {
        let n = part + 1
        func pick(_ keys: [String]) -> String { part < keys.count ? AureaText.t(keys[part]) : AureaText.t("shape3d_part_n", n) }
        switch kind {
        case 0: return pick(["shape3d_part_front", "shape3d_part_back", "shape3d_part_right", "shape3d_part_left", "shape3d_part_top", "shape3d_part_bottom"])
        case 1: return pick(["shape3d_part_upper", "shape3d_part_lower"])
        case 2: return pick(["shape3d_part_top", "shape3d_part_bottom", "shape3d_part_side"])
        case 3: return pick(["shape3d_part_base", "shape3d_part_side"])
        case 4: return pick(["shape3d_part_base", "shape3d_part_front", "shape3d_part_right", "shape3d_part_back", "shape3d_part_left"])
        case 6: return part == 5 ? AureaText.t("shape3d_part_center") : AureaText.t("shape3d_part_tip", n)
        case 7: return pick(["shape3d_part_left", "shape3d_part_right"])
        case 8: return pick(["shape3d_part_top", "shape3d_part_body", "shape3d_part_bottom"])
        case 10...14, 18: return pick(["shape3d_part_front", "shape3d_part_back", "shape3d_part_side"])
        case 16: return pick(["shape3d_part_upper", "shape3d_part_lower"])
        case 17: return pick(["shape3d_part_front", "shape3d_part_back", "shape3d_part_outer", "shape3d_part_inner"])
        case Self.cloud: return AureaText.t("shape3d_part_volume")
        case Self.plane: return AureaText.t("pbr_surface")
        default: return AureaText.t("shape3d_part_n", n)
        }
    }
}

/// Receita lida do motor: forma, cor RGBA (sRGB) e "tem imagem" por parte.
struct Shape3DInfo {
    let kind: Int
    let colors: [[Float]]
    let images: [Bool]
    init?(_ raw: [Float]) {
        guard raw.count >= 2 else { return nil }
        let n = Int(raw[1])
        guard n > 0, raw.count >= 2 + n * 5 else { return nil }
        kind = Int(raw[0])
        colors = (0..<n).map { Array(raw[(2 + $0 * 5)..<(6 + $0 * 5)]) }
        images = (0..<n).map { raw[6 + $0 * 5] > 0.5 }
    }
}

/// Ícone de cada forma (traço fino com uma parte em destaque) — Shape3DIcons.kt.
struct Shape3DGlyph: View {
    let kind: Int
    var body: some View {
        Canvas { context, size in
            let s = min(size.width, size.height)
            let o = CGPoint(x: (size.width - s) / 2, y: (size.height - s) / 2)
            func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint { CGPoint(x: o.x + x * s, y: o.y + y * s) }
            let line = GraphicsContext.Shading.color(AureaColors.text)
            let face = GraphicsContext.Shading.color(AureaColors.accent.opacity(0.55))
            let width = s * 0.055
            func poly(_ pts: [CGPoint], fill: Bool = false) {
                var path = Path()
                path.addLines(pts)
                path.closeSubpath()
                if fill { context.fill(path, with: face) }
                context.stroke(path, with: line, lineWidth: width)
            }
            switch kind {
            case 0:
                poly([p(0.18, 0.34), p(0.62, 0.34), p(0.62, 0.84), p(0.18, 0.84)], fill: true)
                poly([p(0.18, 0.34), p(0.38, 0.16), p(0.82, 0.16), p(0.62, 0.34)])
                poly([p(0.62, 0.34), p(0.82, 0.16), p(0.82, 0.66), p(0.62, 0.84)])
            case 1:
                var top = Path()
                top.addArc(center: p(0.5, 0.5), radius: s * 0.36, startAngle: .degrees(180), endAngle: .degrees(360), clockwise: false)
                top.closeSubpath()
                context.fill(top, with: face)
                context.stroke(Path(ellipseIn: CGRect(x: o.x + 0.14 * s, y: o.y + 0.14 * s, width: 0.72 * s, height: 0.72 * s)), with: line, lineWidth: width)
                context.stroke(Path(ellipseIn: CGRect(x: o.x + 0.14 * s, y: o.y + 0.42 * s, width: 0.72 * s, height: 0.16 * s)), with: line, lineWidth: width)
            case 2:
                let cap = Path(ellipseIn: CGRect(x: o.x + 0.22 * s, y: o.y + 0.12 * s, width: 0.56 * s, height: 0.2 * s))
                context.fill(cap, with: face)
                context.stroke(cap, with: line, lineWidth: width)
                var sides = Path()
                sides.move(to: p(0.22, 0.22)); sides.addLine(to: p(0.22, 0.78))
                sides.move(to: p(0.78, 0.22)); sides.addLine(to: p(0.78, 0.78))
                sides.addArc(center: p(0.5, 0.78), radius: 0.28 * s, startAngle: .degrees(0), endAngle: .degrees(180), clockwise: false)
                context.stroke(sides, with: line, lineWidth: width)
            case 3:
                poly([p(0.5, 0.12), p(0.2, 0.76), p(0.8, 0.76)], fill: true)
                context.stroke(Path(ellipseIn: CGRect(x: o.x + 0.2 * s, y: o.y + 0.68 * s, width: 0.6 * s, height: 0.16 * s)), with: line, lineWidth: width)
            case 4:
                poly([p(0.5, 0.12), p(0.16, 0.72), p(0.56, 0.86)], fill: true)
                poly([p(0.5, 0.12), p(0.56, 0.86), p(0.86, 0.66)])
            case 5:
                var quarter = Path()
                quarter.addArc(center: p(0.5, 0.5), radius: 0.3 * s, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
                context.stroke(quarter, with: .color(AureaColors.accent.opacity(0.75)), lineWidth: 0.2 * s)
                context.stroke(Path(ellipseIn: CGRect(x: o.x + 0.1 * s, y: o.y + 0.1 * s, width: 0.8 * s, height: 0.8 * s)), with: line, lineWidth: width)
                context.stroke(Path(ellipseIn: CGRect(x: o.x + 0.3 * s, y: o.y + 0.3 * s, width: 0.4 * s, height: 0.4 * s)), with: line, lineWidth: width)
            case 6:
                let pts = (0..<10).map { k -> CGPoint in
                    let r: CGFloat = k % 2 == 0 ? 0.42 : 0.18
                    let a = -CGFloat.pi / 2 + CGFloat(k) * .pi / 5
                    return p(0.5 + r * cos(a), 0.54 + r * sin(a))
                }
                poly([pts[0], pts[1], pts[9]], fill: true)
                poly(pts)
            case 7:
                var half = Path()
                half.move(to: p(0.5, 0.3))
                half.addCurve(to: p(0.12, 0.4), control1: p(0.5, 0.1), control2: p(0.1, 0.12))
                half.addCurve(to: p(0.5, 0.86), control1: p(0.14, 0.6), control2: p(0.4, 0.72))
                half.closeSubpath()
                context.fill(half, with: face)
                var full = Path()
                full.move(to: p(0.5, 0.3))
                full.addCurve(to: p(0.12, 0.4), control1: p(0.5, 0.1), control2: p(0.1, 0.12))
                full.addCurve(to: p(0.5, 0.86), control1: p(0.14, 0.6), control2: p(0.4, 0.72))
                full.addCurve(to: p(0.88, 0.4), control1: p(0.6, 0.72), control2: p(0.86, 0.6))
                full.addCurve(to: p(0.5, 0.3), control1: p(0.9, 0.12), control2: p(0.5, 0.1))
                context.stroke(full, with: line, lineWidth: width)
            case 8:
                var cap = Path()
                cap.addArc(center: p(0.5, 0.3), radius: 0.2 * s, startAngle: .degrees(180), endAngle: .degrees(360), clockwise: false)
                cap.closeSubpath()
                context.fill(cap, with: face)
                context.stroke(Path(roundedRect: CGRect(x: o.x + 0.3 * s, y: o.y + 0.1 * s, width: 0.4 * s, height: 0.8 * s), cornerRadius: 0.2 * s),
                               with: line, lineWidth: width)
                var bands = Path()
                bands.move(to: p(0.3, 0.3)); bands.addLine(to: p(0.7, 0.3))
                bands.move(to: p(0.3, 0.7)); bands.addLine(to: p(0.7, 0.7))
                context.stroke(bands, with: line, lineWidth: s * 0.04)
            case 10...14:
                let sides = [3, 5, 6, 8, 10][kind - 10]
                let front = (0..<sides).map { index in
                    let angle = -.pi / 2 + Double(2 * index + (sides.isMultiple(of: 2) ? 1 : 0)) * .pi / Double(sides)
                    return p(0.43 + 0.32 * CGFloat(cos(angle)), 0.57 + 0.32 * CGFloat(sin(angle)))
                }
                let back = front.map { CGPoint(x: $0.x + 0.16 * s, y: $0.y - 0.13 * s) }
                poly(back)
                for (a, b) in zip(front, back) {
                    var edge = Path(); edge.move(to: a); edge.addLine(to: b)
                    context.stroke(edge, with: line, lineWidth: width)
                }
                poly(front, fill: true)
            case 15:
                poly([p(0.48, 0.12), p(0.13, 0.76), p(0.81, 0.81)], fill: true)
                for corner in [p(0.48, 0.12), p(0.13, 0.76), p(0.81, 0.81)] {
                    var edge = Path(); edge.move(to: p(0.58, 0.66)); edge.addLine(to: corner)
                    context.stroke(edge, with: line, lineWidth: width)
                }
            case 16:
                let top = p(0.53, 0.15), left = p(0.14, 0.44), right = p(0.84, 0.42)
                let center = p(0.43, 0.55), bottom = p(0.56, 0.86)
                poly([top, left, center], fill: true)
                poly([top, right, bottom, left])
                for corner in [top, right, bottom] {
                    var edge = Path(); edge.move(to: center); edge.addLine(to: corner)
                    context.stroke(edge, with: line, lineWidth: width)
                }
            case 17:
                for y in [CGFloat(0.23), 0.35] {
                    let start = p(0.15, y)
                    context.stroke(Path(ellipseIn: CGRect(origin: start, size: CGSize(width: 0.7 * s, height: 0.45 * s))),
                                   with: line, lineWidth: width)
                }
                context.stroke(Path(ellipseIn: CGRect(origin: p(0.29, 0.4), size: CGSize(width: 0.42 * s, height: 0.17 * s))),
                               with: .color(AureaColors.accent), lineWidth: width)
            case 18:
                let outline = [p(0.12, 0.46), p(0.53, 0.46), p(0.53, 0.29), p(0.86, 0.59),
                               p(0.53, 0.84), p(0.53, 0.71), p(0.12, 0.71)]
                poly(outline.map { CGPoint(x: $0.x + 0.03 * s, y: $0.y - 0.12 * s) })
                poly(outline, fill: true)
            case Shape3DState.cloud:
                var cloud = Path()
                cloud.move(to: p(0.25, 0.76))
                cloud.addCurve(to: p(0.28, 0.46), control1: p(0.05, 0.76), control2: p(0.07, 0.46))
                cloud.addCurve(to: p(0.70, 0.44), control1: p(0.30, 0.21), control2: p(0.65, 0.19))
                cloud.addCurve(to: p(0.75, 0.76), control1: p(0.95, 0.44), control2: p(0.96, 0.76))
                cloud.closeSubpath()
                context.fill(cloud, with: face)
                context.stroke(cloud, with: line, lineWidth: width)
            case Shape3DState.plane:
                poly([p(0.12, 0.65), p(0.34, 0.34), p(0.88, 0.34), p(0.66, 0.65)], fill: true)
            default:
                poly([p(0.5, 0.1), p(0.22, 0.46), p(0.5, 0.56)], fill: true)
                poly([p(0.5, 0.1), p(0.78, 0.46), p(0.5, 0.9), p(0.22, 0.46)])
                var facets = Path()
                facets.move(to: p(0.22, 0.46)); facets.addLine(to: p(0.5, 0.56)); facets.addLine(to: p(0.78, 0.46))
                facets.move(to: p(0.5, 0.1)); facets.addLine(to: p(0.5, 0.9))
                context.stroke(facets, with: line, lineWidth: s * 0.04)
            }
        }
    }
}

/// Pontos das partes + dedo, por cima do preview, só no modo de parte.
@MainActor struct Shape3DPartOverlay: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = Shape3DState.shared
    @ObservedObject private var viewZoom = StageViewZoom.shared
    @State private var started = false
    @State private var moved = false
    @State private var last = CGPoint.zero
    @State private var pinchStart: [Float]?

    var body: some View {
        if state.active(model) {
            GeometryReader { geo in
                let placed = StageZoomMath.fit(size: geo.size,
                                               composition: CGSize(width: CGFloat(model.compositionWidth), height: CGFloat(model.compositionHeight)),
                                               zoom: viewZoom.zoom, pan: viewZoom.pan)
                Canvas { context, _ in
                    _ = state.revision
                    _ = model.status.playhead
                    draw(&context, placed.scale, placed.origin)
                }
                .contentShape(Rectangle())
                .gesture(DragGesture(minimumDistance: 0)
                    .onChanged { v in changed(v, placed.scale, placed.origin) }
                    .onEnded { v in ended(v, placed.scale, placed.origin) })
                .simultaneousGesture(MagnificationGesture().simultaneously(with: RotationGesture())
                    .onChanged { v in pinch(scale: v.first ?? 1, angle: v.second ?? .zero) }
                    .onEnded { _ in endPinch() })
            }
        }
    }

    private func parts() -> [Float] { model.engine.shape3DParts(state.layer).map(\.floatValue) }

    private func draw(_ context: inout GraphicsContext, _ fit: CGFloat, _ origin: CGPoint) {
        let p = parts(), f = Shape3DState.partFloats, selected = state.part
        for i in 0..<(p.count / f) where p[i * f + 13] > 0.5 {
            let c = CGPoint(x: origin.x + CGFloat(p[i * f + 11]) * fit, y: origin.y + CGFloat(p[i * f + 12]) * fit)
            let r: CGFloat = i == selected ? 7 : 4.5
            dot(&context, c, r + 1.5, StageInk.outlineUnder)
            dot(&context, c, r, i == selected ? AureaColors.accent : .white)
            if p[i * f + 10] > 0.5 {   // keyframe no cabeçote
                context.stroke(Path(ellipseIn: CGRect(x: c.x - r - 4, y: c.y - r - 4, width: 2 * (r + 4), height: 2 * (r + 4))),
                               with: .color(AureaColors.accent), lineWidth: 2)
            }
        }
    }
    private func dot(_ context: inout GraphicsContext, _ c: CGPoint, _ r: CGFloat, _ color: Color) {
        context.fill(Path(ellipseIn: CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r)), with: .color(color))
    }

    private func pick(_ point: CGPoint, _ fit: CGFloat, _ origin: CGPoint) -> Int {
        let p = parts(), f = Shape3DState.partFloats
        var best: CGFloat = 36, found = -1
        for i in 0..<(p.count / f) where p[i * f + 13] > 0.5 {
            let c = CGPoint(x: origin.x + CGFloat(p[i * f + 11]) * fit, y: origin.y + CGFloat(p[i * f + 12]) * fit)
            let d = hypot(point.x - c.x, point.y - c.y)
            if d < best { best = d; found = i }
        }
        return found
    }

    private func changed(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        if !started { started = true; moved = false; last = v.startLocation }
        guard pinchStart == nil else { return }
        if !moved && hypot(v.translation.width, v.translation.height) < 8 { return }
        if !moved { moved = true; model.beginShapeGesture("mover parte") }
        guard fit > 0 else { return }
        let dx = Float((v.location.x - last.x) / fit), dy = Float((v.location.y - last.y) / fit)
        last = v.location
        if dx == 0 && dy == 0 { return }
        if model.status.playing != 0 { model.playPause() }
        model.shapePartDragScreen(state.layer, part: state.part, dx: dx, dy: dy)
    }

    private func ended(_ v: DragGesture.Value, _ fit: CGFloat, _ origin: CGPoint) {
        defer { started = false }
        if moved {
            moved = false
            if pinchStart == nil { model.endShapeGesture() }
            return
        }
        guard pinchStart == nil, fit > 0 else { return }
        // Toque: outra parte = escolhe; vazio = volta à forma inteira.
        state.choose(model, pick(v.startLocation, fit, origin))
        model.refreshModel(force: true)
    }

    private func pinch(scale: CGFloat, angle: Angle) {
        if pinchStart == nil {
            if moved { model.endShapeGesture(); moved = false }
            guard let v = model.shapePartValues(state.layer, part: state.part) else { return }
            pinchStart = Array(v.prefix(9))
            model.beginShapeGesture("pinça da parte")
        }
        guard let start = pinchStart else { return }
        var out = start
        for i in 6...8 {
            let s = start[i] * Float(scale)
            out[i] = abs(s) < 0.01 ? 0.01 : min(100, max(-100, s))
        }
        // Horário na tela = giro negativo em Z do modelo (Z aponta para quem olha).
        out[5] = start[5] - Float(angle.degrees)
        model.setShapePart(state.layer, part: state.part, values: out, mask: (0b111 << 6) | (1 << 5), inGesture: true)
    }
    private func endPinch() {
        guard pinchStart != nil else { return }
        pinchStart = nil
        model.endShapeGesture()
    }
}

/// Qual aba do painel 3D mostra a forma: Cor (só a nuvem; as outras usam Model3DColorView), Imagem ou Partes.
enum Shape3DPanelPage { case material, image, shape }

@MainActor
/// 1.2.0 (F7): um material de um pacote PBR em ZIP, como o motor reconheceu
/// (`scene3d::import_pbr_archive`). `maps` na ordem do motor: albedo, normal,
/// roughness, metallic, ao, height, emissive, opacity, orm ("" = não veio); as 6
/// primeiras são a ordem dos mapas da forma 3D e do terreno. Par do Android.
struct PbrArchiveMaterial: Identifiable {
    let id = UUID()
    let name: String
    let normalDirectX: Bool
    let maps: [String]
    let unknown: [String]
    static let mapCount = 9, shapeMaps = 6
    static let mapKeys = ["pbr_base_color", "pbr_normal", "pbr_roughness", "pbr_metallic", "pbr_ao", "pbr_height"]
    var recognized: [Int] { (0..<PbrArchiveMaterial.shapeMaps).filter { $0 < maps.count && !maps[$0].isEmpty } }

    /// A resposta plana da ponte: [código, n, por material: nome, dx, 9 mapas, k, k caminhos].
    static func parse(_ r: [String]) -> (code: Int, materials: [PbrArchiveMaterial]) {
        let code = r.first.flatMap { Int($0) } ?? 10
        let count = r.count > 1 ? Int(r[1]) ?? 0 : 0
        var out: [PbrArchiveMaterial] = []
        var i = 2
        for _ in 0..<max(0, count) {
            guard i + 2 + mapCount <= r.count else { break }
            let name = r[i], dx = r[i + 1] == "1"
            let maps = Array(r[(i + 2)..<(i + 2 + mapCount)])
            i += 2 + mapCount
            let k = i < r.count ? max(0, Int(r[i]) ?? 0) : 0
            i += 1
            let end = min(r.count, i + k)
            let unknown = i < end ? Array(r[i..<end]) : []
            i += k
            out.append(PbrArchiveMaterial(name: name, normalDirectX: dx, maps: maps, unknown: unknown))
        }
        return (code, out)
    }

    /// Extrai e reconhece (pasta nova em Documents/Media/Materiais). Fora da thread principal.
    static func load(_ url: URL) -> (code: Int, materials: [PbrArchiveMaterial]) {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        let zip = FileManager.default.temporaryDirectory.appendingPathComponent("material-\(UUID().uuidString).zip")
        defer { try? FileManager.default.removeItem(at: zip) }
        guard (try? FileManager.default.copyItem(at: url, to: zip)) != nil else { return (10, []) }
        let parent = AureaPaths.media.appendingPathComponent("Materiais", isDirectory: true)
        try? FileManager.default.createDirectory(at: parent, withIntermediateDirectories: true)
        let dir = parent.appendingPathComponent(UUID().uuidString, isDirectory: true)
        return parse(AureaEngine.importPbrArchive(zip.path, to: dir.path))
    }
}

/// 1.2.0 (F7): "Importar material (.zip)" (par do `PbrArchiveButton` do Android).
struct PbrArchiveButton: View {
    let tag: String
    let apply: (PbrArchiveMaterial) -> Void
    @State private var picking = false
    @State private var busy = false
    @State private var summary: String?
    @State private var choices: [PbrArchiveMaterial] = []
    @Environment(\.amParams) private var am

    private func use(_ m: PbrArchiveMaterial) {
        apply(m)
        var parts = [AureaText.t("f7_import_recognized", m.name, m.recognized.map { AureaText.t(PbrArchiveMaterial.mapKeys[$0]) }.joined(separator: ", "))]
        if m.normalDirectX { parts.append(AureaText.t("f7_import_dx")) }
        if !m.unknown.isEmpty { parts.append(AureaText.t("f7_import_unknown", m.unknown.count)) }
        summary = parts.joined(separator: "\n")
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 4) {
            if am {
                AmNavRow(glyph: CupertinoGlyph.Plus, label: AureaText.t(busy ? "pbr_applying" : "f7_import_zip"), tag: tag, enabled: !busy) { picking = true }
            } else {
                T3DChip(label: AureaText.t(busy ? "pbr_applying" : "f7_import_zip"), on: false) {
                    if !busy { picking = true }
                }.accessibilityIdentifier(tag)
            }
            if let summary {
                Text(summary).font(.aurea(size: 12)).foregroundColor(AureaColors.muted).kitInset().accessibilityIdentifier("\(tag).summary")
            }
        }
        .fileImporter(isPresented: $picking, allowedContentTypes: [.zip]) { result in
            guard case let .success(url) = result else { return }
            busy = true
            summary = nil
            DispatchQueue.global(qos: .userInitiated).async {
                let r = PbrArchiveMaterial.load(url)
                DispatchQueue.main.async {
                    busy = false
                    if r.code != 0 || r.materials.isEmpty { summary = AureaText.t("f7_import_none") }
                    else if r.materials.count == 1 { use(r.materials[0]) }
                    else { choices = r.materials }
                }
            }
        }
        .confirmationDialog(AureaText.t("f7_import_choose"), isPresented: Binding(get: { !choices.isEmpty }, set: { if !$0 { choices = [] } }),
                            // 1.2.2: conteúdo congelado pelo `presenting:`; mudar os botões/título com o aviso aberto aborta o app no UIKit.
                            titleVisibility: .automatic, presenting: choices.isEmpty ? nil : choices) { offered in
            ForEach(offered) { m in Button(m.name) { use(m) } }
            Button(AureaText.t("common_cancel"), role: .cancel) { }
        }
    }
}

private struct ShapePbrSheet: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let layer: Int64
    let installed: Int
    @State private var options: [Float]
    @State private var tab = 0
    @State private var files: [Int: URL] = [:]
    @State private var removed: Set<Int> = []
    @State private var picking = false
    @State private var slot = 0
    @State private var painting = false
    @State private var paintedURL: URL?
    @State private var applying = false
    @State private var error: String?
    private let maps = ["pbr_base_color", "pbr_normal", "pbr_roughness", "pbr_metallic", "pbr_ao", "pbr_height"]
    private let modes = ["pbr_uniform", "pbr_mask", "pbr_noise", "pbr_height", "pbr_curvature"]

    init(layer: Int64, state: [NSNumber]) {
        self.layer = layer
        installed = state.first?.intValue ?? 0
        _options = State(initialValue: state.count == 9 ? state.dropFirst().map(\.floatValue)
                         : [1024, 0, 1, 1, 0.5, 0.15, 6, 0])
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                Picker(AureaText.t("pbr_title"), selection: $tab) {
                    Text(AureaText.t("pbr_base")).tag(0)
                    Text(AureaText.t("pbr_overlay")).tag(1)
                    Text(AureaText.t("pbr_blend")).tag(2)
                }
                .pickerStyle(.segmented)
                .padding(.horizontal, 16)
                .padding(.top, 8)
                ScrollView {
                    VStack(alignment: .leading, spacing: 12) {
                        if tab < 2 {
                            // 1.2.0 (F7): o pacote PBR em ZIP preenche os mapas desta aba (corrigíveis abaixo).
                            PbrArchiveButton(tag: "shape3d.pbr.zip\(tab)") { m in
                                for i in 0..<PbrArchiveMaterial.shapeMaps where i < m.maps.count && !m.maps[i].isEmpty {
                                    files[tab * maps.count + i] = URL(fileURLWithPath: m.maps[i])
                                    removed.remove(tab * maps.count + i)
                                }
                                if m.normalDirectX { options[7] = 1 }
                            }
                            ForEach(maps.indices, id: \.self) { index in
                                mapRow(maps[index], tab * maps.count + index)
                            }
                        } else {
                            blendControls
                        }
                    }.padding(16)
                }
                if let error {
                    Text(AureaText.t(error)).font(.footnote).foregroundStyle(.red)
                        .frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 16)
                }
                if applying { ProgressView().padding(.top, 8) }
                Button {
                    error = nil
                    applying = true
                    model.applyShapePbr(layer, files: files, removed: removed, options: options) { code in
                        applying = false
                        switch code {
                        case 0: dismiss()
                        case 8, 9, 20: error = "pbr_memory_error"
                        case 14: error = "pbr_map_error"
                        default: error = "pbr_apply_error"
                        }
                    }
                } label: {
                    Text(AureaText.t(applying ? "pbr_applying" : "pbr_apply"))
                        .frame(maxWidth: .infinity, minHeight: 36)
                }
                .buttonStyle(.borderedProminent)
                .accessibilityIdentifier("shape3d.pbr.apply")
                .padding(16)
            }
            .disabled(applying)
            .background(AureaColors.background.ignoresSafeArea())
            .tint(AureaColors.accent)
            .navigationTitle(AureaText.t("pbr_title"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(AureaText.t("common_close")) { dismiss() }.disabled(applying)
                }
            }
        }
        .interactiveDismissDisabled(applying)
        .fileImporter(isPresented: $picking, allowedContentTypes: [.image]) { result in
            if case let .success(url) = result {
                files[slot] = url
                removed.remove(slot)
            }
        }
        .sheet(isPresented: $painting) {
            ShapePbrMaskPainter { url in
                if let paintedURL { try? FileManager.default.removeItem(at: paintedURL) }
                paintedURL = url
                files[12] = url
                removed.remove(12)
                painting = false
            }
        }
        .onDisappear {
            if let paintedURL { try? FileManager.default.removeItem(at: paintedURL) }
        }
    }

    private var blendControls: some View {
        VStack(alignment: .leading, spacing: 14) {
            Picker(AureaText.t("pbr_mode"), selection: $options[1]) {
                ForEach(modes.indices, id: \.self) { index in Text(AureaText.t(modes[index])).tag(Float(index)) }
            }
            if options[1] == 1 {
                mapRow("pbr_mask", 12)
                Button(AureaText.t("pbr_paint")) { painting = true }
            }
            slider("pbr_strength", 2, 0...1, percent: true)
            if options[1] > 0 {
                slider("pbr_threshold", 4, 0...1, percent: true)
                slider("pbr_softness", 5, 0...1, percent: true)
            }
            if options[1] == 2 { slider("pbr_noise_scale", 6, 1...48, step: 1) }
            Divider()
            slider("pbr_repeat", 3, 0.25...64, step: 0.25)
            Picker(AureaText.t("pbr_resolution"), selection: $options[0]) {
                Text("1K").tag(Float(1024))
                Text("2K").tag(Float(2048))
            }
            Toggle(AureaText.t("pbr_normal_flip"), isOn: Binding(
                get: { options[7] > 0 }, set: { options[7] = $0 ? 1 : 0 }
            ))
        }
    }

    private func mapRow(_ key: String, _ index: Int) -> some View {
        let present = !removed.contains(index) && (files[index] != nil || installed & (1 << index) != 0)
        return HStack(spacing: 10) {
            Text(AureaText.t(key)).frame(maxWidth: .infinity, alignment: .leading)
            Button(AureaText.t(present ? "pbr_replace" : "pbr_choose")) { slot = index; picking = true }
                .accessibilityLabel(AureaText.t(present ? "pbr_replace" : "pbr_choose") + " · " + AureaText.t(key))
            if present {
                Button(role: .destructive) { files.removeValue(forKey: index); removed.insert(index) } label: {
                    AureaSymbol(systemName: "minus.circle")
                }.accessibilityLabel(AureaText.t("pbr_remove") + " · " + AureaText.t(key))
            }
        }.frame(minHeight: 44)
    }

    private func slider(_ key: String, _ index: Int, _ range: ClosedRange<Float>, step: Float = 0.01,
                        percent: Bool = false) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            HStack {
                Text(AureaText.t(key))
                Spacer()
                Text(percent ? "\(Int((options[index] * 100).rounded()))%"
                     : options[index].formatted(.number.precision(.fractionLength(0...2))))
                    .monospacedDigit()
            }
            Slider(value: $options[index], in: range, step: step) { Text(AureaText.t(key)) }
        }
    }
}

@MainActor
private struct ShapePbrMaskPainter: View {
    private struct Stroke {
        var points: [CGPoint]
        let erase: Bool
    }

    @Environment(\.dismiss) private var dismiss
    @State private var strokes: [Stroke] = []
    @State private var erase = false
    @State private var drawing = false
    @State private var error = false
    @State private var pointCount = 0
    let useMask: (URL) -> Void

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    Text(AureaText.t("pbr_paint_help")).foregroundStyle(AureaColors.muted)
                    GeometryReader { geometry in
                        Canvas { context, size in
                            for stroke in strokes {
                                let color: Color = stroke.erase ? .black : .white
                                let width = size.width * 0.07
                                let points = stroke.points.map { CGPoint(x: $0.x * size.width, y: $0.y * size.height) }
                                guard let first = points.first else { continue }
                                if points.count == 1 {
                                    let dot = CGRect(x: first.x - width / 2, y: first.y - width / 2, width: width, height: width)
                                    context.fill(Path(ellipseIn: dot), with: .color(color))
                                } else {
                                    context.stroke(Path { $0.addLines(points) }, with: .color(color),
                                                   style: StrokeStyle(lineWidth: width, lineCap: .round, lineJoin: .round))
                                }
                            }
                        }
                        .background(Color.black)
                        .clipped()
                        .accessibilityIdentifier("shape3d.pbr.maskCanvas")
                        .accessibilityLabel(AureaText.t("pbr_paint"))
                        .gesture(DragGesture(minimumDistance: 0)
                            .onChanged { gesture in
                                guard pointCount < 8192, geometry.size.width > 0, geometry.size.height > 0 else { return }
                                let point = CGPoint(x: gesture.location.x / geometry.size.width,
                                                    y: gesture.location.y / geometry.size.height)
                                if drawing {
                                    strokes[strokes.count - 1].points.append(point)
                                } else {
                                    strokes.append(Stroke(points: [point], erase: erase))
                                    drawing = true
                                }
                                pointCount += 1
                            }
                            .onEnded { _ in drawing = false })
                    }.aspectRatio(1, contentMode: .fit)
                    Toggle(AureaText.t("pbr_erase"), isOn: $erase)
                    if error { Text(AureaText.t("pbr_apply_error")).foregroundStyle(.red) }
                }.padding(16)
            }
            .background(AureaColors.background)
            .tint(AureaColors.accent)
            .navigationTitle(AureaText.t("pbr_paint"))
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(AureaText.t("common_close")) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(AureaText.t("pbr_use_mask"), action: save).disabled(strokes.isEmpty)
                }
            }
        }
    }

    private func save() {
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        format.opaque = true
        let size = CGSize(width: 512, height: 512)
        let bytes = UIGraphicsImageRenderer(size: size, format: format).pngData { context in
            let cg = context.cgContext
            cg.setFillColor(UIColor.black.cgColor)
            cg.fill(CGRect(origin: .zero, size: size))
            cg.setLineWidth(36)
            cg.setLineCap(.round)
            cg.setLineJoin(.round)
            for stroke in strokes {
                guard let first = stroke.points.first else { continue }
                let color = (stroke.erase ? UIColor.black : UIColor.white).cgColor
                let origin = CGPoint(x: first.x * size.width, y: first.y * size.height)
                if stroke.points.count == 1 {
                    cg.setFillColor(color)
                    cg.fillEllipse(in: CGRect(x: origin.x - 18, y: origin.y - 18, width: 36, height: 36))
                } else {
                    cg.beginPath()
                    cg.move(to: origin)
                    for point in stroke.points.dropFirst() {
                        cg.addLine(to: CGPoint(x: point.x * size.width, y: point.y * size.height))
                    }
                    cg.setStrokeColor(color)
                    cg.strokePath()
                }
            }
        }
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("pbr-mask-\(UUID()).png")
        do {
            try bytes.write(to: url, options: .atomic)
            useMask(url)
        } catch {
            self.error = true
        }
    }
}

/// Seção "Partes" do painel 3D (Shape3DSection.kt): as fichas das partes nas
/// duas abas — Material com a cor; Partes com o reset (a parte anda no palco)
/// e, sem parte, o "Dividir" do cubo. A imagem e a animação com números viraram
/// os efeitos Trocar textura 3D e Animar parte 3D.
struct Shape3DPanelSection: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var state = Shape3DState.shared
    @ObservedObject private var thumbs = MaterialThumbStore.shared
    let layerId: Int64
    var page: Shape3DPanelPage = .material
    @State private var picking = false
    @State private var showPbr = false
    @State private var pendingColor: DispatchWorkItem?
    @State private var gestureOpen = false
    @State private var splitAxis = 0
    @State private var splitCount = 3
    @State private var positionAxis = 0
    @State private var rotationAxis = 0
    @State private var selectedVector: String?
    @State private var activeScalar: String?
    @Environment(\.amParams) private var am
    @Environment(\.aureaMin) private var bare

    /// Jeito do Alight Motion (par do Shape3DSection.kt): partes num cartão, dividir noutro.
    @ViewBuilder private func amShape(_ info: Shape3DInfo, _ part: Int, _ title: String) -> some View {
        AmCard(title + " · " + AureaText.t("shape3d_parts"), id: "shape3d.parts") {
            partChips(info, part).padding(.horizontal, 8)
            if part >= 0, let values = model.shapePartValues(layerId, part: part) { amPart(part, values) }
        }
        if part < 0 && info.kind == 0 {
            // Só o cubo (e as fatias dele) divide em partes.
            AmCard(AureaText.t("shape3d_split_title"), id: "shape3d.split") {
                AmChoiceRow(label: AureaText.t("shape3d_split_axis"), options: ["X", "Y", "Z"], selected: splitAxis, tag: "shape3d.split.axis") { splitAxis = $0 }
                T3DRow(label: AureaText.t("shape3d_split_count"), value: Float(splitCount), step: 0.08, range: 2...16, reset: 3, rowTag: "split",
                       onStart: {}, onValue: { splitCount = Int($0.rounded()) }, onEnd: {}, onCommit: { splitCount = Int($0.rounded()) })
                AmNavRow(label: AureaText.t("shape3d_split_apply"), tag: "shape3d.split.apply", chevron: false) {
                    model.splitShape3D(layerId, axis: splitAxis, count: splitCount)
                }
            }
        }
    }
    /// A parte escolhida: o ◆ do trilho marca as 9 trilhas dela.
    private func amPart(_ part: Int, _ v: [Float]) -> some View {
        let animated = UInt32(v[9]), here = UInt32(v[10])
        let mark = {
            _ = model.engine.toggleShape3DPartKey(layerId, part: Int32(part))
            state.revision += 1
            model.refreshModel(force: true)
        }
        return AmRowHost(row: "shape3d.part.\(part)", look: here != 0 ? .keyHere : animated != 0 ? .animated : .none, toggle: mark) { _, focus in
            if bare {
                // O ◆ da parte inteira (as 9 trilhas dela).
                MinLine(label: AureaText.t("amin_part_pose"), look: here != 0 ? .keyHere : animated != 0 ? .animated : .none,
                        keyTag: "shape3d.key", onKey: mark) { EmptyView() }
            }
            partRows(part, v, focus: focus)
            AmNavRow(glyph: CupertinoGlyph.ArrowCounterclockwise, label: AureaText.t("shape3d_reset"), tag: "shape3d.part.reset", chevron: false) { resetPart(part) }
        }
    }
    private func resetPart(_ part: Int) {
        _ = model.engine.resetShape3DPart(layerId, part: Int32(part))
        state.revision += 1
        model.refreshModel(force: true)
    }

    var body: some View {
        let _ = model.status.modelRevision
        let _ = model.localPlayhead
        let _ = state.revision
        if let info = model.shape3DInfo(layerId) {
            let part = state.part(model)
            let cloud = info.kind == Shape3DState.cloud
            let title = AureaText.t(Shape3DState.names.indices.contains(info.kind) ? Shape3DState.names[info.kind] : "shape3d_title")
            if am && page == .shape { AnyView(VStack(alignment: .leading, spacing: 0) { amShape(info, part, title) }) } else {
            VStack(alignment: .leading, spacing: 0) {
                if page == .shape {
                    Text(title + " · " + AureaText.t("shape3d_parts"))
                        .font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.bottom, 6)
                }
                if page == .image && info.colors.count > 1 {
                    // 18/12/2026: o seletor de material (rascunho do dono) no lugar da fileira cortada.
                    MaterialPickerView(
                        title: AureaText.t("ui3d_tab_material"),
                        options: [MaterialOption(id: -1, label: AureaText.t("shape3d_whole"), image: partThumb(0),
                                                 fallback: AureaColorSpace.color(info.colors[0]), tag: "shape3d.image.all")]
                            + info.colors.indices.map { i in
                                MaterialOption(id: i, label: Shape3DState.partLabel(kind: info.kind, part: i), image: partThumb(i),
                                               fallback: AureaColorSpace.color(info.colors[i]), tag: "shape3d.image.part.\(i)")
                            },
                        selected: part, tag: "shape3d.image.picker") { choose($0) }
                } else if page == .shape { partChips(info, part) }
                if page == .material {
                    let shown = part >= 0 && part < info.colors.count ? info.colors[part] : (info.colors.first ?? [1, 1, 1, 1])
                    if am {
                        AmCard(AureaText.t("ui3d_tab_material"), id: "panel3d.material") {
                            AmColorRow(label: AureaText.t("panel_cor"), rgba: shown, tag: "shape3d.color") { openColor(cloud ? 0 : part, shown) }
                            if cloud { cloudMaterialControls() }
                        }
                    } else {
                    HStack {
                        Text(AureaText.t("panel_cor")).font(.aurea(size: 13))
                        Spacer()
                        Button { openColor(cloud ? 0 : part, shown) } label: {
                            ColorDot3D(rgba: shown)
                        }.buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t("panel_cor"))
                    }.frame(height: 44)
                    if cloud { cloudMaterialControls() }
                    }
                } else if page == .image {
                    // Imagem no material da parte (ou de todas, "Tudo"): a textura de cor base da
                    // forma; o efeito "Trocar textura 3D" continua para trocar por parte.
                    let hasImage = part >= 0 ? (part < info.images.count && info.images[part]) : info.images.contains(true)
                    ImagePickRows(has: hasImage, tag: "shape3d.image", onPick: { picking = true }) {
                        _ = model.engine.setShape3DPartStyle(layerId, part: Int32(part), color: nil, image: "")
                        state.revision += 1
                        model.refreshModel(force: true)
                    }

                    // 18/12/2026: linha de navegação (ícone, nome, ›) no lugar do texto solto.
                    NavRow3D(glyph: CupertinoGlyph.SquareOnSquare, title: AureaText.t("pbr_title"), id: "shape3d.pbr") { showPbr = true }
                    .sheet(isPresented: $showPbr) {
                        ShapePbrSheet(layer: layerId, state: model.engine.shapePbr(layerId))
                            .environmentObject(model)
                    }
                } else if part >= 0, let values = model.shapePartValues(layerId, part: part) {
                    partControls(part, values)
                } else if info.kind == 0 {
                    // Só o cubo (e as fatias dele) divide em partes.
                    splitControls()
                }
            }
            .padding(.bottom, am ? 0 : 14)
            .sheet(isPresented: $picking) {
                ShellMediaPicker(selectionLimit: 1, filter: .images) { items in
                    picking = false
                    if let (url, _) = items.first { model.setShapePartImage(layerId, part: state.part(model), url: url) }
                }
            }
            }
        }
    }

    /// As fichas das partes (a bola é o material da parte, feita pelo motor).
    private func partChips(_ info: Shape3DInfo, _ part: Int) -> some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                chip(AureaText.t("shape3d_whole"), on: part < 0) { choose(-1) }.accessibilityIdentifier("shape3d.part.all")
                ForEach(0..<info.colors.count, id: \.self) { i in
                    chip(Shape3DState.partLabel(kind: info.kind, part: i), on: part == i, dot: AureaColorSpace.color(info.colors[i]),
                         thumb: partThumb(i)) {
                        choose(part == i ? -1 : i)
                    }.accessibilityIdentifier("shape3d.part.\(i)")
                }
            }
        }
    }

    @ViewBuilder private func cloudMaterialControls() -> some View {
        let values = model.engine.materials(forLayer: layerId).map(\.floatValue)
        if values.count >= 8 {
            ForEach(4...5, id: \.self) { param in
                let key = param == 4 ? "shape3d_cloud_density" : "shape3d_cloud_detail"
                let value = values[2 + param]
                ruler(AureaText.t(key), value: value, step: 0.005, min: 0, max: 1,
                      shown: "\(Int((value * 100).rounded()))%", animated: false, control: key) { amount in
                    if model.engine.setMaterial(forLayer: layerId, index: 0, param: UInt32(param), value: amount) {
                        model.refreshModel(force: true)
                    }
                }.accessibilityIdentifier("shape3d.cloud.\(param)")
            }
        }
    }

    /// Numeric part controls read the same native pose and keyframe flags as
    /// the stage gizmo; the reset button remains in the existing part panel.
    @ViewBuilder private func partControls(_ part: Int, _ v: [Float]) -> some View {
        HStack(spacing: 6) {
            chip(AureaText.t("shape3d_reset"), on: false) { resetPart(part) }.accessibilityIdentifier("shape3d.reset")
        }.padding(.vertical, 4)
        partRows(part, v)
        hint("shape3d_part_hint")
    }
    @ViewBuilder private func partRows(_ part: Int, _ v: [Float], focus: @escaping () -> Void = {}) -> some View {
        let animated = UInt32(v[9]), here = UInt32(v[10])
        partVector(part, values: Array(v[0..<3]), base: 0, label: AureaText.t("fx_posicao"), step: 0.005,
                   range: -5...5, unit: "", decimals: 2, animated: animated, here: here, focus: focus)
        partVector(part, values: Array(v[3..<6]), base: 3, label: AureaText.t("panel_rotacao"), step: 1,
                   range: -3600...3600, unit: "°", decimals: 0, animated: animated, here: here, focus: focus)
        ruler(AureaText.t("panel_escala"), value: v[6], step: 0.005, min: 0.01, max: 20,
              shown: "\(Int((v[6] * 100).rounded()))%", animated: animated & (0b111 << 6) != 0,
              look: here & (0b111 << 6) != 0 ? .keyHere : animated & (0b111 << 6) != 0 ? .animated : .none, focus: focus) { value in
            model.setShapePart(layerId, part: part, values: (0..<9).map { $0 >= 6 ? value : 0 }, mask: 0b111 << 6, inGesture: true)
        }
    }

    private func partVector(_ part: Int, values: [Float], base: Int, label: String, step: Float,
                            range: ClosedRange<Float>, unit: String, decimals: Int, animated: UInt32, here: UInt32,
                            focus: @escaping () -> Void) -> some View {
        let project = model.projectGeneration, composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        let key = base == 0 ? "position" : "rotation"
        let axis = base == 0 ? positionAxis : rotationAxis
        let mask = UInt32(0b111) << UInt32(base)
        let send: (Int, Float) -> Void = { index, amount in
            guard model.projectGeneration == project, model.primarySelection == layerId,
                  (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
            var out = [Float](repeating: 0, count: 9); out[base + index] = amount
            model.setShapePart(layerId, part: part, values: out, mask: 1 << UInt32(base + index), inGesture: true)
        }
        return VectorPropertyRow(label: label, values: values, axes: ["X", "Y", "Z"], selectedAxis: axis,
            unitsPerPoint: step, range: range, formattedValue: { _, value in comUnidade(numeroPtBr(value, casas: decimals), unit) },
            compactValue: { _, value in compactPropertyNumber(value, decimals: decimals) },
            enabled: !(model.layers.first { $0.id == layerId }?.locked ?? true),
            selected: selectedVector == key, look: here & mask != 0 ? .keyHere : animated & mask != 0 ? .animated : .none,
            identifier: "shape3d.part.\(key)", onSelect: { index in
                focus()
                selectedVector = key
                if base == 0 { positionAxis = index } else { rotationAxis = index }
            }, onKeypad: { index in
                model.numericKeypad = KeypadRequest(title: label + " · " + ["X", "Y", "Z"][index],
                    value: values[index], unit: unit, min: range.lowerBound, max: range.upperBound, decimals: decimals) { amount in
                    model.beginShapeGesture("parte da forma 3D"); send(index, amount); model.endShapeGesture()
                }
            }, onBegin: { model.beginShapeGesture("parte da forma 3D") }, onValue: send, onEnd: { model.endShapeGesture() })
            .id("shape.vector:\(model.projectGeneration):\(model.composition[AureaCompositionId] ?? ""):\(layerId):\(part):\(base)")
    }

    /// "Dividir em partes" do cubo (Shape3DSection.kt SplitCubeBox): eixo, quantas
    /// partes (2..16, padrão 3) e o botão. Quem divide é o motor (Engine::split_shape3d).
    @ViewBuilder private func splitControls() -> some View {
        Text(AureaText.t("shape3d_split_title"))
            .font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.muted).padding(.top, 14).padding(.bottom, 6)
        HStack(spacing: 6) {
            Text(AureaText.t("shape3d_split_axis")).font(.aurea(size: 13))
            Spacer()
            ForEach(0..<3, id: \.self) { a in
                let name = ["X", "Y", "Z"][a]
                chip(name, on: splitAxis == a) { splitAxis = a }
                    .accessibilityLabel(AureaText.t("shape3d_split_axis_desc", name))
                    .accessibilityAddTraits(splitAxis == a ? .isSelected : [])
                    .accessibilityIdentifier("shape3d.split.axis.\(a)")
            }
        }.frame(height: 44)
        HStack(spacing: 6) {
            Text(AureaText.t("shape3d_split_count")).font(.aurea(size: 13))
            Spacer()
            chip("−", on: false) { splitCount = max(2, splitCount - 1) }
                .accessibilityLabel(AureaText.t("shape3d_split_less"))
                .accessibilityIdentifier("shape3d.split.less")
            Text("\(splitCount)").font(.aurea(size: 14, weight: .bold)).frame(width: 36)
                .accessibilityLabel(AureaText.t("shape3d_split_count_desc", splitCount))
            chip("+", on: false) { splitCount = min(16, splitCount + 1) }
                .accessibilityLabel(AureaText.t("shape3d_split_more"))
                .accessibilityIdentifier("shape3d.split.more")
        }.frame(height: 44)
        chip(AureaText.t("shape3d_split_apply"), on: true, verb: true) {
            model.splitShape3D(layerId, axis: splitAxis, count: splitCount)
        }
        .accessibilityIdentifier("shape3d.split.apply")
        .padding(.vertical, 4)
        hint("shape3d_split_hint")
    }

    private func choose(_ p: Int) {
        state.choose(model, p)
        model.refreshModel(force: true)
    }

    private func openColor(_ part: Int, _ initial: [Float]) {
        let target = layerId
        model.beginGesture("cor da parte")
        gestureOpen = true
        model.colorSheet = ColorSheetRequest(title: AureaText.t("ds_cor"), initial: initial, withAlpha: false, onChange: { r, g, b, _ in
            // Arrasto na roda: a malha acompanha em passos curtos (90 ms), como no Android.
            pendingColor?.cancel()
            let work = DispatchWorkItem {
                _ = model.engine.setShape3DPartStyle(target, part: Int32(part), color: [r, g, b, 1].map { NSNumber(value: $0) }, image: nil)
                state.revision += 1
            }
            pendingColor = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.09, execute: work)
        }, onDone: {
            if let work = pendingColor { work.cancel(); work.perform(); pendingColor = nil }
            if gestureOpen { gestureOpen = false; model.endGesture() }
        })
    }

    private func hint(_ key: String) -> some View {
        Text(AureaText.t(key)).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted).padding(.top, 6)
    }

    /// Bola do material da parte `i` (material i do asset da forma), pedida de
    /// novo quando o modelo muda (cor, imagem, desfazer).
    private func partThumb(_ i: Int) -> UIImage? {
        let key = "m:\(layerId):\(i)"
        let engine = model.engine, target = layerId
        thumbs.request(key, revision: model.status.modelRevision) {
            engine.materialPreview(target, material: UInt32(i), size: materialThumbSide)
        }
        return thumbs.image(key)
    }

    private func chip(_ label: String, on: Bool, dot: Color? = nil, thumb: UIImage? = nil, verb: Bool = false, action: @escaping () -> Void) -> some View {
        // `verb`: uma ação ("Dividir"), não uma escolha; sem caixas ela é só a palavra na cor da marca.
        let ink: Color = bare ? (verb ? AureaSkin.brand : minInk(on)) : on ? AureaColors.accent : AureaColors.text
        return Button(action: action) {
            HStack(spacing: 6) {
                // Parte: a bola do material (com a imagem, se houver); a cor chapada até ela chegar.
                if let dot { MaterialBallView(image: thumb, fallback: dot, size: 26) }
                Text(label).font(bare ? minFont(on, 13) : .aurea(size: 12)).foregroundStyle(ink)
            }
            .padding(.leading, dot == nil ? 12 : 6).padding(.trailing, 12).padding(.vertical, dot == nil ? 6 : 3)
            .frame(minHeight: am ? 38 : 44)
            .background(bare ? Color.clear : on ? AureaColors.accentDim : am ? AureaColors.fxLowSurface : AureaColors.chip, in: RoundedRectangle(cornerRadius: am ? AmMetrics.radius : 8))
            .overlay(alignment: .bottom) { if bare { MinDot(on: on && !verb) } }
            .contentShape(Rectangle())
        }.buttonStyle(AureaPressStyle())
    }

    private func ruler(_ label: String, value: Float, step: Float, min: Float, max: Float, shown: String, animated: Bool,
                       control: String = "scale", look: KeyframeLook = .none, focus: @escaping () -> Void = {},
                       onValue: @escaping (Float) -> Void) -> some View {
        let project = model.projectGeneration, composition = (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value
        let locked = model.selectedLayer?.locked == true
        let finish = { if activeScalar == control { activeScalar = nil; model.endShapeGesture() } }
        let send: (Float) -> Void = { amount in
            guard !locked, model.projectGeneration == project, model.primarySelection == layerId,
                  (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
            onValue(amount)
        }
        let choose = { focus(); selectedVector = control }
        let begin = { choose(); activeScalar = control; model.beginShapeGesture(label) }
        let typed = {
            guard !locked, activeScalar == nil else { return }; choose()
            model.numericKeypad = KeypadRequest(title: label, value: value * 100, unit: "%", min: min * 100, max: max * 100, decimals: 1) { amount in
                guard model.projectGeneration == project, model.primarySelection == layerId,
                      (model.composition[AureaCompositionId] as? NSNumber)?.uint64Value == composition else { return }
                model.beginShapeGesture(label); send(amount / 100); model.endShapeGesture()
            }
        }
        return Group {
        if am {
            AmRuler(label: label, value: value, step: step, range: min...max, text: shown, selected: selectedVector == control || activeScalar == control,
                    enabled: !locked, look: look, identifier: "shape3d.part.\(control)", onSelect: choose, onBegin: begin, onValue: send, onEnd: finish,
                    onKeypad: typed)
        } else {
        PropertyCustomRow(label, selected: selectedVector == control, onSelect: { selectedVector = control }) {
            HStack(spacing: 8) {
                TickRuler(value: { value }, unitsPerDp: step, active: selectedVector == control || activeScalar == control, height: ParamRowDims.labelH)
                    .frame(maxWidth: .infinity)
                    .valueDrag(enabled: !locked, start: { value }, unitsPerDp: { step }, min: min, max: max,
                               onStart: begin, onValue: send,
                               onEnd: finish)
                ParamValueBox(shown, onTap: typed)
            }
        }
        }
        }.onDisappear(perform: finish)
         .id("shape.\(control):\(project):\(composition ?? 0):\(layerId):\(state.part(model))")
    }
}
