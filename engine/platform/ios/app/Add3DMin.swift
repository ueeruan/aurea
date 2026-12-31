// ADICIONAR 3D sem caixas (31/12/2026): as formas desenhadas numa fileira e "Criar" embaixo.
// Um toque cria. As ações são as mesmas da grade antiga (AddPanelView.swift). Par do Android: Add3DMin.kt.
import SwiftUI

/// A forma pintada com a cor do tema: vermelho da imagem = luz sobre a cor; verde = brilho branco.
/// Uma imagem por forma (a ordem de `Shape3DState.names`), desenho nosso.
struct Shape3DPicture: View {
    let kind: Int
    var body: some View {
        if let image = Shape3DPaint.image(kind: kind, color: AureaSkin.brand) {
            Image(uiImage: image).resizable().interpolation(.high).scaledToFit().accessibilityHidden(true)
        } else {
            Shape3DGlyph(kind: kind).padding(6)
        }
    }
}

@MainActor
private enum Shape3DPaint {
    private static let cache = NSCache<NSString, UIImage>()

    static func image(kind: Int, color: Color) -> UIImage? {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 1
        UIColor(color).getRed(&r, green: &g, blue: &b, alpha: &a)
        let key = "\(kind)/\(Int(r * 255))/\(Int(g * 255))/\(Int(b * 255))" as NSString
        if let done = cache.object(forKey: key) { return done }
        guard let source = UIImage(named: "shape3d_pic_\(kind)")?.cgImage else { return nil }
        let width = source.width, height = source.height
        guard let space = CGColorSpace(name: CGColorSpace.sRGB),
              let context = CGContext(data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4, space: space,
                                      bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
              let data = context.data else { return nil }
        context.draw(source, in: CGRect(x: 0, y: 0, width: width, height: height))
        let pixels = data.bindMemory(to: UInt8.self, capacity: width * height * 4)
        let tint: [Float] = [Float(r), Float(g), Float(b)]
        for i in stride(from: 0, to: width * height * 4, by: 4) {
            // As cores já vêm multiplicadas pelo alfa; o piso de 20 % também entra multiplicado.
            let light = Float(pixels[i]), shine = Float(pixels[i + 1]), alpha = Float(pixels[i + 3])
            for c in 0..<3 {
                let value: Float = tint[c] * 0.84 * light + shine + tint[c] * 0.2 * alpha
                pixels[i + c] = UInt8(max(0, min(alpha, value)))
            }
        }
        guard let painted = context.makeImage() else { return nil }
        let result = UIImage(cgImage: painted)
        cache.setObject(result, forKey: key)
        return result
    }
}

/// `shapes` na ordem do catálogo (com o tipo de cada uma); `create` são os seis de "Criar"; `more` o resto.
struct Add3DMinGrid: View {
    let shapes: [(kind: Int, cell: ObjectCell)]
    let create: [ObjectCell]
    let more: [ObjectCell]
    let moreOpen: Bool
    let footer: String
    let warning: String

    var body: some View {
        ScrollView(.vertical) {
            VStack(alignment: .leading, spacing: 0) {
                if !moreOpen {
                    MinStrip(gap: 4, tag: "add.model3d.shapes") {
                        ForEach(shapes, id: \.kind) { item in
                            MinItem(label: item.cell.label, on: false, tag: item.cell.tag, width: 76, figure: 58, dot: false, onTap: item.cell.action) {
                                Shape3DPicture(kind: item.kind).frame(width: 56, height: 56)
                            }
                        }
                    }
                    Text(AureaText.t("amin_create")).font(.aurea(size: 15, weight: .semibold)).foregroundStyle(AureaColors.text)
                        .padding(.leading, 16).padding(.top, 10).padding(.bottom, 2)
                        .accessibilityAddTraits(.isHeader)
                }
                cells(moreOpen ? more : create)
                Text(footer).font(minFont(false, 11.5)).foregroundStyle(AureaColors.muted)
                    .padding(.horizontal, 16).padding(.top, 12)
                Text(warning).font(minFont(false, 11.5)).foregroundStyle(AureaColors.warning)
                    .padding(.horizontal, 16).padding(.top, 6).padding(.bottom, 12)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("add.objects.grid")
    }

    private func cells(_ list: [ObjectCell]) -> some View {
        let columns: [GridItem] = Array(repeating: GridItem(.flexible(), spacing: 4, alignment: .top), count: 3)
        return LazyVGrid(columns: columns, spacing: 8) {
            ForEach(list) { cell in
                MinItem(label: cell.label, on: false, tag: cell.tag, width: 112, figure: 40, lines: moreOpen ? 2 : 1, dot: false, onTap: cell.action) {
                    face(cell)
                }
                .overlay(alignment: .topTrailing) { if cell.locked { HyperLockBadge().padding(.trailing, 22).allowsHitTesting(false) } }
            }
        }
        .padding(.horizontal, 8).padding(.vertical, 4)
    }

    @ViewBuilder private func face(_ cell: ObjectCell) -> some View {
        if cell.tag == "add.model3d.text" {
            Text("Aa").font(.aurea(size: 25, weight: .bold)).foregroundStyle(AureaColors.text)
        } else if let icon = cell.icon {
            icon.frame(width: 28, height: 28)
        } else if let glyph = cell.glyph {
            CupertinoGlyph.text(glyph, size: 27, color: AureaColors.text)
        }
    }
}
