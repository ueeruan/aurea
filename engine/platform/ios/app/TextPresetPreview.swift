import SwiftUI
import ImageIO

/// Prévia REAL dos presets de texto: quadros que o próprio motor desenhou
/// (tools/build_text_preset_previews.py → engine/assets/text_presets). Um atlas
/// JPEG por preset, fundo preto, desenhado em "tela" sobre o cartão escuro.
/// Mesmo arquivo e mesma regra do Android (TextPresetPreviewPlayer.kt).
enum TextPresetPreviewArchive {
    static let frame = 144
    static let columns = 6
    /// O último quadro fica parado antes de recomeçar (o texto pronto).
    static let hold: TimeInterval = 0.9
    /// Altura mínima do recorte (px do quadro): as duas linhas do texto de amostra cabem.
    static let minWindow = 116

    struct Segment { let offset: UInt64; let length: Int; let frames: Int; let fps: Int }

    private static let pack = Bundle.main.url(forResource: "text_preset_previews", withExtension: "jpgpack")
    static let index: [UInt32: Segment] = {
        guard let url = Bundle.main.url(forResource: "text_preset_preview_index", withExtension: "json"),
              let data = try? Data(contentsOf: url),
              let raw = try? JSONDecoder().decode([String: [UInt64]].self, from: data) else { return [:] }
        var out: [UInt32: Segment] = [:]
        for (key, f) in raw {
            guard let id = UInt32(key), f.count == 4, let length = Int(exactly: f[1]), (1...1_048_576).contains(length),
                  let frames = Int(exactly: f[2]), (1...120).contains(frames),
                  let fps = Int(exactly: f[3]), (1...30).contains(fps) else { continue }
            out[id] = Segment(offset: f[0], length: length, frames: frames, fps: fps)
        }
        return out
    }()
    private static let cache: NSCache<NSNumber, CGImage> = {
        let cache = NSCache<NSNumber, CGImage>()
        cache.totalCostLimit = 16 * 1024 * 1024
        return cache
    }()

    static func has(_ preset: UInt32?) -> Bool { preset.map { index[$0] != nil } ?? false }

    static func atlas(for preset: UInt32) -> CGImage? {
        let key = NSNumber(value: preset)
        if let hit = cache.object(forKey: key) { return hit }
        guard let s = index[preset], let pack else { return nil }
        do {
            let file = try FileHandle(forReadingFrom: pack)
            defer { try? file.close() }
            let size = try file.seekToEnd()
            guard s.offset <= size, UInt64(s.length) <= size - s.offset else { return nil }
            try file.seek(toOffset: s.offset)
            guard let data = try file.read(upToCount: s.length), data.count == s.length,
                  let source = CGImageSourceCreateWithData(data as CFData, nil),
                  let image = CGImageSourceCreateImageAtIndex(source, 0, [kCGImageSourceShouldCacheImmediately: true] as CFDictionary),
                  image.width == frame * columns, image.height == (s.frames + columns - 1) / columns * frame else { return nil }
            cache.setObject(image, forKey: key, cost: image.bytesPerRow * image.height)
            return image
        } catch { return nil }
    }
}

/// Os quadros reais do preset, em loop, cortados para caber no cartão (texto no meio).
struct TextPresetPreview: View {
    let preset: UInt32
    @State private var atlas: CGImage?
    @State private var began = Date()

    var body: some View {
        Group {
            if let atlas, let s = TextPresetPreviewArchive.index[preset] {
                SwiftUI.TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { timeline in
                    Canvas { context, size in
                        let play = Double(s.frames) / Double(s.fps)
                        let t = timeline.date.timeIntervalSince(began).truncatingRemainder(dividingBy: play + TextPresetPreviewArchive.hold)
                        let frame = min(s.frames - 1, Int(t * Double(s.fps)))
                        let side = TextPresetPreviewArchive.frame
                        // Recorte no meio, sem deformar: guarda ao menos as duas linhas do texto;
                        // num cartão largo o resto fica preto (some no "tela"). Par do Android.
                        let aspect = size.width / max(1, size.height)
                        let srcH = min(side, max(TextPresetPreviewArchive.minWindow, Int((CGFloat(side) / aspect).rounded())))
                        let srcW = min(side, Int((CGFloat(srcH) * aspect).rounded()))
                        let scale = min(size.width / CGFloat(srcW), size.height / CGFloat(srcH))
                        let dst = CGSize(width: CGFloat(srcW) * scale, height: CGFloat(srcH) * scale)
                        let x = frame % TextPresetPreviewArchive.columns * side + (side - srcW) / 2
                        let y = frame / TextPresetPreviewArchive.columns * side + (side - srcH) / 2
                        guard let crop = atlas.cropping(to: CGRect(x: x, y: y, width: srcW, height: srcH)) else { return }
                        context.blendMode = .screen
                        context.draw(Image(decorative: crop, scale: 1),
                                     in: CGRect(x: (size.width - dst.width) / 2, y: (size.height - dst.height) / 2, width: dst.width, height: dst.height))
                    }
                }
            } else {
                Color.clear
            }
        }
        .accessibilityHidden(true)
        .accessibilityIdentifier("textPreset.preview.\(preset)")
        .task(id: preset) {
            began = Date()
            let id = preset
            atlas = await Task.detached(priority: .userInitiated) { TextPresetPreviewArchive.atlas(for: id) }.value
        }
    }
}
