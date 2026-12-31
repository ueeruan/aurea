// =============================================================================
//  Aurea / platform / ios / app / CustomThemes.swift
//
//  F13 (1.2.0) — TEMAS PERSONALIZADOS: contraste, modelo, formatos, a loja e a
//  imagem de fundo. Par exato de `ui/theme/ThemeContrast.kt`, `CustomThemes.kt`
//  e `CustomThemeStore.kt` do Android: mesmos números, mesmos ids, MESMO JSON.
//
//  Um tema próprio = um tema pronto de BASE (fundos, superfícies, textos) + a
//  cor PRIMÁRIA (o `accent`: destaques, ícones acesos, o "+") + a SECUNDÁRIA (o
//  `brand`: botão principal, segmento ativo, pílula escolhida) + uma imagem de
//  fundo opcional (só Home e Ajustes) com desfoque e escurecimento. Temas para
//  todos (sem paywall). Quem não cria tema vê exatamente o app de hoje.
//
//  GUARDADO (UserDefaults "aurea.theme.custom"; no Android, "tema.custom"):
//    {"version":1,"themes":[{"id":"t1a2b3c","name":"Meu tema","base":"amoled",
//      "primary":"#0A84FF","secondary":"#0A84FF","image":"t1a2b3c-1702.jpg",
//      "imageTone":"#C8C8C8","blur":12,"dim":40}]}
//  A escolha fica na chave de sempre ("aurea.theme") com o valor "custom:<id>";
//  uma versão antiga lê isso como id desconhecido e cai no AMOLED.
//
//  ARQUIVO .aureatheme (exportar/importar; JSON UTF-8):
//    {"format":"aurea.theme","version":1,"name":"…","base":"amoled",
//     "primary":"#RRGGBB","secondary":"#RRGGBB","blur":12,"dim":40,
//     "image":"<JPEG em base64, lado maior ≤ 1600 px>"}   ← "image" opcional
// =============================================================================
import SwiftUI
import UIKit

// MARK: - Contraste (WCAG 2.x)

/// A matemática do contraste (funções puras sobre ARGB `UInt32`). Verificações:
///
///     primary_text   cor primária sobre o fundo e a folha do tema      ≥ 4,5
///     primary_image  cor primária sobre a imagem escurecida (ícones)   ≥ 3,0
///     on_primary     tinta (clara/escura) sobre a cor primária         ≥ 4,5
///     on_secondary   tinta (clara/escura) sobre a cor secundária       ≥ 4,5
///     image_text     texto claro da interface sobre a imagem           ≥ 4,5
///
/// A folha "elevada" (cartões, #1C1C1E no AMOLED) fica de fora de primary_text: o
/// próprio azul do AMOLED dá 4,45:1 nela e um tema novo nasce com as cores da base.
enum ThemeContrast {
    static let text = 4.5
    static let graphic = 3.0
    static let lightInk: UInt32 = 0xFFF7F9FB
    static let darkInk: UInt32 = 0xFF0B0E12
    static let maxDim = 90
    /// Folga de arredondamento: 4,4999:1 conta como 4,5:1 (o laranja do Sunset).
    static let eps = 0.005

    static let primaryText = "primary_text"
    static let primaryImage = "primary_image"
    static let onPrimary = "on_primary"
    static let onSecondary = "on_secondary"
    static let imageText = "image_text"

    static func passes(_ ratio: Double, _ target: Double) -> Bool { ratio + eps >= target }
    /// A razão para mostrar: 1 casa, truncada (nunca arredonda para cima).
    static func display(_ ratio: Double) -> Double { (ratio * 10 + 1e-9).rounded(.down) / 10 }

    private static func channel(_ c: UInt32) -> Double {
        let s = Double(c) / 255
        return s <= 0.04045 ? s / 12.92 : pow((s + 0.055) / 1.055, 2.4)
    }
    static func luminance(_ argb: UInt32) -> Double {
        0.2126 * channel(argb >> 16 & 0xFF) + 0.7152 * channel(argb >> 8 & 0xFF) + 0.0722 * channel(argb & 0xFF)
    }
    static func ratio(_ a: UInt32, _ b: UInt32) -> Double {
        let la = luminance(a), lb = luminance(b)
        return (Swift.max(la, lb) + 0.05) / (Swift.min(la, lb) + 0.05)
    }
    static func minRatio(_ color: UInt32, _ backgrounds: [UInt32]) -> Double {
        backgrounds.map { ratio(color, $0) }.min() ?? 21
    }
    static func opaque(_ argb: UInt32) -> UInt32 { argb | 0xFF00_0000 }
    /// `top` por cima de `bottom` com opacidade `alpha` (0...1), resultado opaco.
    static func blend(_ top: UInt32, _ bottom: UInt32, _ alpha: Double) -> UInt32 {
        let a = Swift.min(Swift.max(alpha, 0), 1)
        func mix(_ shift: UInt32) -> UInt32 {
            let t = Double(top >> shift & 0xFF), b = Double(bottom >> shift & 0xFF)
            return UInt32(Swift.min(Swift.max((t * a + b * (1 - a)).rounded(), 0), 255))
        }
        return 0xFF00_0000 | mix(16) << 16 | mix(8) << 8 | mix(0)
    }
    /// A tinta sobre `fill`: a clara quando já passa de 4,5:1, senão a de maior contraste.
    static func inkOn(_ fill: UInt32) -> UInt32 {
        let light = ratio(lightInk, fill)
        if passes(light, text) { return lightInk }
        return light >= ratio(darkInk, fill) ? lightInk : darkInk
    }
    static func dimmed(_ image: UInt32, overlay: UInt32, dimPercent: Int) -> UInt32 {
        blend(overlay, image, Double(dimPercent) / 100)
    }
    /// O menor escurecimento (0...90 %) que deixa `text` com `target`; −1 se nem o máximo basta.
    static func minDimPercent(_ image: UInt32, overlay: UInt32, text color: UInt32, target: Double) -> Int {
        for p in 0...maxDim where passes(ratio(color, dimmed(image, overlay: overlay, dimPercent: p)), target) { return p }
        return -1
    }
    /// A cor "de risco" da imagem: o pixel no percentil 90 de luminância.
    static func brightSample(_ pixels: [UInt32]) -> UInt32 {
        guard !pixels.isEmpty else { return 0xFF00_0000 }
        let sorted = pixels.sorted { luminance($0) < luminance($1) }
        return opaque(sorted[Int((Double(sorted.count - 1) * 0.9).rounded())])
    }

    // HSL: só a luminosidade muda ao ajustar (a matiz da pessoa fica).
    static func toHsl(_ argb: UInt32) -> (h: Double, s: Double, l: Double) {
        let r = Double(argb >> 16 & 0xFF) / 255, g = Double(argb >> 8 & 0xFF) / 255, b = Double(argb & 0xFF) / 255
        let hi = Swift.max(r, g, b), lo = Swift.min(r, g, b)
        let l = (hi + lo) / 2
        if hi == lo { return (0, 0, l) }
        let d = hi - lo
        let s = l > 0.5 ? d / (2 - hi - lo) : d / (hi + lo)
        var h: Double
        if hi == r { h = (g - b) / d + (g < b ? 6 : 0) } else if hi == g { h = (b - r) / d + 2 } else { h = (r - g) / d + 4 }
        h *= 60
        return (h, s, l)
    }
    static func fromHsl(_ h: Double, _ s: Double, _ l: Double) -> UInt32 {
        let ll = Swift.min(Swift.max(l, 0), 1), ss = Swift.min(Swift.max(s, 0), 1)
        let c = (1 - abs(2 * ll - 1)) * ss
        let hh = (h.truncatingRemainder(dividingBy: 360) + 360).truncatingRemainder(dividingBy: 360) / 60
        let x = c * (1 - abs(hh.truncatingRemainder(dividingBy: 2) - 1))
        let rgb: (Double, Double, Double)
        switch hh {
        case ..<1: rgb = (c, x, 0)
        case ..<2: rgb = (x, c, 0)
        case ..<3: rgb = (0, c, x)
        case ..<4: rgb = (0, x, c)
        case ..<5: rgb = (x, 0, c)
        default: rgb = (c, 0, x)
        }
        let m = ll - c / 2
        func byte(_ v: Double) -> UInt32 { UInt32(Swift.min(Swift.max(((v + m) * 255).rounded(), 0), 255)) }
        return 0xFF00_0000 | byte(rgb.0) << 16 | byte(rgb.1) << 8 | byte(rgb.2)
    }
    /// A cor mais parecida com `color` que passa em `ok` (luminosidade HSL ±1 % por vez;
    /// empate = a mais clara). Já passando, a mesma cor; nada passando, uma das tintas.
    static func adjust(_ color: UInt32, ok: (UInt32) -> Bool) -> UInt32 {
        let start = opaque(color)
        if ok(start) { return start }
        let hsl = toHsl(start)
        for step in 1...100 {
            let d = Double(step) / 100
            let up = fromHsl(hsl.h, hsl.s, hsl.l + d)
            if hsl.l + d <= 1 + 1e-9 && ok(up) { return up }
            let down = fromHsl(hsl.h, hsl.s, hsl.l - d)
            if hsl.l - d >= -1e-9 && ok(down) { return down }
        }
        return ok(lightInk) ? lightInk : darkInk
    }

    struct Input: Equatable {
        var primary: UInt32
        var secondary: UInt32
        var background: UInt32
        var surface: UInt32
        var imageSample: UInt32? = nil
        var dimPercent: Int = 0
    }
    struct Check: Equatable {
        let id: String
        let ratio: Double
        let target: Double
        var ok: Bool { ThemeContrast.passes(ratio, target) }
    }

    private static func imageBackdrop(_ input: Input) -> UInt32? {
        input.imageSample.map { dimmed($0, overlay: input.background, dimPercent: input.dimPercent) }
    }
    private static func primaryOk(_ c: UInt32, _ input: Input, _ image: UInt32?) -> Bool {
        passes(minRatio(c, [input.background, input.surface]), text)
            && (image.map { passes(ratio(c, $0), graphic) } ?? true)
            && passes(ratio(inkOn(c), c), text)
    }
    private static func secondaryOk(_ c: UInt32) -> Bool { passes(ratio(inkOn(c), c), text) }

    static func evaluate(_ input: Input) -> [Check] {
        let image = imageBackdrop(input)
        let p = opaque(input.primary), s = opaque(input.secondary)
        var out = [Check(id: primaryText, ratio: minRatio(p, [input.background, input.surface]), target: text)]
        if let image { out.append(Check(id: primaryImage, ratio: ratio(p, image), target: graphic)) }
        out.append(Check(id: onPrimary, ratio: ratio(inkOn(p), p), target: text))
        out.append(Check(id: onSecondary, ratio: ratio(inkOn(s), s), target: text))
        if let image { out.append(Check(id: imageText, ratio: ratio(lightInk, image), target: text)) }
        return out
    }
    static func legible(_ input: Input) -> Bool { evaluate(input).allSatisfy(\.ok) }

    /// "Ajustar contraste": escurece a imagem o mínimo que o texto pede e depois
    /// clareia/escurece cada cor o mínimo que a regra pede. O que passa não muda.
    static func fix(_ input: Input) -> Input {
        var dim = Swift.min(Swift.max(input.dimPercent, 0), maxDim)
        if let sample = input.imageSample,
           !passes(ratio(lightInk, dimmed(sample, overlay: input.background, dimPercent: dim)), text) {
            let need = minDimPercent(sample, overlay: input.background, text: lightInk, target: text)
            dim = need < 0 ? maxDim : Swift.max(dim, need)
        }
        var dimmedInput = input
        dimmedInput.dimPercent = dim
        let base = dimmedInput
        let image = imageBackdrop(base)
        var next = base
        next.primary = adjust(input.primary) { primaryOk($0, base, image) }
        next.secondary = adjust(input.secondary) { secondaryOk($0) }
        return next
    }
}

// MARK: - Cor ↔ ARGB

extension Color {
    /// ARGB opaco da cor (sRGB). As paletas são `Color(hex:)` em sRGB, então volta exato.
    var aureaArgb: UInt32 {
        var r: CGFloat = 0, g: CGFloat = 0, b: CGFloat = 0, a: CGFloat = 0
        UIColor(self).getRed(&r, green: &g, blue: &b, alpha: &a)
        func byte(_ v: CGFloat) -> UInt32 { UInt32(Swift.min(Swift.max((v * 255).rounded(), 0), 255)) }
        return 0xFF00_0000 | byte(r) << 16 | byte(g) << 8 | byte(b)
    }
}

// MARK: - Modelo

/// Um tema próprio. `image` = nome do arquivo na pasta de temas (nil = sem imagem).
struct CustomTheme: Equatable, Identifiable {
    var id: String
    var name: String
    var base: String
    var primary: UInt32
    var secondary: UInt32
    var image: String? = nil
    /// Cor de risco da imagem (percentil 90), para o contraste sem decodificar.
    var imageTone: UInt32? = nil
    var blur: Int = CustomThemeCodec.defaultBlur
    var dim: Int = CustomThemeCodec.defaultDim

    /// O id salvo na chave do tema ("custom:<id>").
    var themeId: String { CustomThemeCodec.prefix + id }

    func contrastInput() -> ThemeContrast.Input {
        let b = AureaPalette.of(base)
        return ThemeContrast.Input(primary: primary, secondary: secondary, background: b.background.aureaArgb,
                                   surface: b.surface.aureaArgb, imageSample: imageTone, dimPercent: dim)
    }
    /// As cores e o escurecimento ajustados pelo `ThemeContrast.fix`.
    func legible() -> CustomTheme {
        let fixed = ThemeContrast.fix(contrastInput())
        var next = self
        next.primary = fixed.primary; next.secondary = fixed.secondary; next.dim = fixed.dimPercent
        return next
    }

    /// A paleta: a base com a primária no `accent` e a secundária no `brand`; os tons
    /// apagados e a tinta (sempre legível) saem delas. Par do `palette()` do Android.
    func palette() -> AureaPalette {
        let b = AureaPalette.of(base)
        let bg = b.background.aureaArgb
        let keyframe = ThemeContrast.blend(0xFFFF_FFFF, primary, 0.4)
        func c(_ v: UInt32) -> Color { Color(hex: ThemeContrast.opaque(v)) }
        return AureaPalette(
            id: themeId,
            brandDeep: c(ThemeContrast.blend(secondary, 0xFF00_0000, 0.5)),
            brand: c(secondary),
            accent: c(primary),
            keyframe: c(keyframe),
            background: b.background, surface: b.surface, surfaceHigh: b.surfaceHigh,
            chip: b.chip, chipHigh: b.chipHigh, border: b.border, muted: b.muted, subtle: b.subtle,
            onAccent: c(ThemeContrast.inkOn(primary)),
            accentDim: c(ThemeContrast.blend(primary, bg, 0.24)),
            keyframeDim: c(ThemeContrast.blend(keyframe, bg, 0.24)),
            stage: b.stage, hairline: b.hairline,
            editorTopBar: b.editorTopBar, editorPanel: b.editorPanel, editorPanelHigh: b.editorPanelHigh,
            pill: b.pill,
            actionDim: c(ThemeContrast.blend(secondary, bg, 0.28)),
            statusBarVeil: b.statusBarVeil, systemBarVeil: b.systemBarVeil,
            tickWeak: b.tickWeak, tickStrong: b.tickStrong, railModeFill: b.railModeFill, fieldFilled: b.fieldFilled,
            editorCanvasOverride: b.editorCanvasOverride, editorBarOverride: b.editorBarOverride,
            editorBarLineOverride: b.editorBarLineOverride, editorRowPillOverride: b.editorRowPillOverride,
            editorGlyphBoxOverride: b.editorGlyphBoxOverride,
            onBrandOverride: c(ThemeContrast.inkOn(secondary)),
            lightRolesOverride: b.lightRolesOverride,
            timelineHeaderOverride: b.timelineHeaderOverride, timelineTimeTabOverride: b.timelineTimeTabOverride,
            timelineDragRowOverride: b.timelineDragRowOverride)
    }
}

/// Os dois formatos (UserDefaults e .aureatheme). Par do `CustomThemeCodec` do Android.
enum CustomThemeCodec {
    static let prefix = "custom:"
    static let version = 1
    static let format = "aurea.theme"
    static let fileExtension = "aureatheme"
    static let defaultBlur = 12
    static let defaultDim = 40
    static let maxBlur = 40
    static let maxName = 40
    static let maxImageSide: CGFloat = 1600
    static let maxFileBytes = 8 * 1024 * 1024
    static let bases = ["night", "amoled", "aurea", "old_aurea", "midnight", "graphite", "emerald", "amethyst", "sunset"]

    static func hex(_ argb: UInt32) -> String { String(format: "#%06X", argb & 0xFF_FFFF) }
    static func parseHex(_ text: String?) -> UInt32? {
        guard var t = text?.trimmingCharacters(in: .whitespaces) else { return nil }
        if t.hasPrefix("#") { t.removeFirst() }
        guard t.count == 6, t.allSatisfy({ $0.isHexDigit }), let v = UInt32(t, radix: 16) else { return nil }
        return 0xFF00_0000 | v
    }
    static func cleanName(_ name: String?, fallback: String) -> String {
        let flat = String((name ?? "").map { (ch: Character) -> Character in
            let control = ch.unicodeScalars.contains { CharacterSet.controlCharacters.contains($0) }
            return ch.isNewline || control ? " " : ch
        })
        let t = String(flat.trimmingCharacters(in: .whitespaces).prefix(maxName)).trimmingCharacters(in: .whitespaces)
        return t.isEmpty ? fallback : t
    }
    static func cleanBase(_ base: String?) -> String { base.flatMap { bases.contains($0) ? $0 : nil } ?? "night" }
    static func cleanImageName(_ name: String?) -> String? {
        guard let name, !name.hasPrefix("."), (1...80).contains(name.count),
              name.unicodeScalars.allSatisfy({ CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-").contains($0) })
        else { return nil }
        return name
    }
    private static func validId(_ id: String) -> Bool {
        (1...40).contains(id.count) && id.unicodeScalars.allSatisfy {
            CharacterSet(charactersIn: "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-").contains($0)
        }
    }
    private static func clamp(_ value: Any?, _ fallback: Int, _ hi: Int) -> Int {
        let v = (value as? NSNumber)?.intValue ?? fallback
        return Swift.min(Swift.max(v, 0), hi)
    }
    private static func write(_ t: CustomTheme) -> [String: Any] {
        ["name": t.name, "base": t.base, "primary": hex(t.primary), "secondary": hex(t.secondary), "blur": t.blur, "dim": t.dim]
    }
    private static func read(_ o: [String: Any], id: String, fallbackName: String) -> CustomTheme? {
        guard let primary = parseHex(o["primary"] as? String) else { return nil }
        return CustomTheme(id: id, name: cleanName(o["name"] as? String, fallback: fallbackName),
                           base: cleanBase(o["base"] as? String), primary: primary,
                           secondary: parseHex(o["secondary"] as? String) ?? primary,
                           blur: clamp(o["blur"], defaultBlur, maxBlur), dim: clamp(o["dim"], defaultDim, ThemeContrast.maxDim))
    }

    static func encodeList(_ themes: [CustomTheme]) -> String {
        let list: [[String: Any]] = themes.map { t in
            var o = write(t)
            o["id"] = t.id
            if let image = t.image { o["image"] = image }
            if let tone = t.imageTone { o["imageTone"] = hex(tone) }
            return o
        }
        let data = (try? JSONSerialization.data(withJSONObject: ["version": version, "themes": list])) ?? Data()
        return String(data: data, encoding: .utf8) ?? "{}"
    }
    /// Lê a lista guardada; entrada quebrada é pulada (nunca derruba a abertura).
    static func decodeList(_ json: String?, fallbackName: String = "Aurea") -> [CustomTheme] {
        guard let data = json?.data(using: .utf8),
              let root = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let list = root["themes"] as? [Any] else { return [] }
        var seen = Set<String>()
        return list.compactMap { item in
            guard let o = item as? [String: Any], let id = o["id"] as? String, validId(id), seen.insert(id).inserted,
                  var theme = read(o, id: id, fallbackName: fallbackName) else { return nil }
            theme.image = cleanImageName((o["image"] as? String).flatMap { $0.isEmpty ? nil : $0 })
            theme.imageTone = parseHex(o["imageTone"] as? String)
            return theme
        }
    }
    static func encodeFile(_ theme: CustomTheme, imageBase64: String?) -> Data? {
        var o = write(theme)
        o["format"] = format; o["version"] = version
        if let imageBase64, !imageBase64.isEmpty { o["image"] = imageBase64 }
        return try? JSONSerialization.data(withJSONObject: o)
    }
    /// Lê um .aureatheme; nil = não é tema do Aurea. Imagem que não decodifica = tema sem imagem.
    static func decodeFile(_ data: Data, newId: String, fallbackName: String) -> (theme: CustomTheme, image: Data?)? {
        guard let o = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              o["format"] as? String == format,
              let v = (o["version"] as? NSNumber)?.intValue, (1...version).contains(v),
              let theme = read(o, id: newId, fallbackName: fallbackName) else { return nil }
        let image = (o["image"] as? String).flatMap { Data(base64Encoded: $0, options: .ignoreUnknownCharacters) }
        return (theme, image?.isEmpty == false ? image : nil)
    }
    /// Um id curto e único (o mesmo jeito do Android: "t" + base 36).
    static func newId(taken: [String], seed: Int64 = Int64(Date().timeIntervalSince1970 * 1000)) -> String {
        var n = seed
        while true {
            let id = "t" + String(n & 0xFF_FFFF_FFFF, radix: 36)
            if !taken.contains(id) { return id }
            n += 1
        }
    }
}

// MARK: - A loja

/// Onde os temas próprios moram no iOS (par do `CustomThemeStore` do Android).
final class CustomThemeStore: ObservableObject {
    static let shared = CustomThemeStore()
    static let defaultsKey = "aurea.theme.custom"
    private static let jpegQuality: CGFloat = 0.85

    @Published private(set) var themes: [CustomTheme]

    private init() {
        themes = CustomThemeCodec.decodeList(UserDefaults.standard.string(forKey: Self.defaultsKey))
    }

    private func persist(_ list: [CustomTheme]) {
        themes = list
        UserDefaults.standard.set(CustomThemeCodec.encodeList(list), forKey: Self.defaultsKey)
    }

    func find(_ themeId: String?) -> CustomTheme? {
        guard let themeId, themeId.hasPrefix(CustomThemeCodec.prefix) else { return nil }
        return themes.first { $0.themeId == themeId }
    }
    var takenIds: [String] { themes.map(\.id) }

    /// Grava (novo ou editado) já legível. Devolve o tema como ficou.
    @discardableResult
    func save(_ theme: CustomTheme) -> CustomTheme {
        let safe = theme.legible()
        var list = themes
        if let at = list.firstIndex(where: { $0.id == safe.id }) { list[at] = safe } else { list.append(safe) }
        persist(list)
        return safe
    }
    func rename(_ id: String, to name: String) {
        persist(themes.map { t in
            var next = t
            if t.id == id { next.name = CustomThemeCodec.cleanName(name, fallback: t.name) }
            return next
        })
    }
    /// Apaga o tema e a imagem; devolve a base dele se estava em uso.
    func delete(_ id: String) -> String? {
        guard let gone = themes.first(where: { $0.id == id }) else { return nil }
        persist(themes.filter { $0.id != id })
        if let image = gone.image { deleteImage(image) }
        return AureaTheme.palette.id == gone.themeId ? gone.base : nil
    }

    // Imagens (Application Support/themes, fora do backup de fotos do usuário).
    static var imageDirectory: URL {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return base.appendingPathComponent("themes", isDirectory: true)
    }
    func imageURL(_ name: String) -> URL { Self.imageDirectory.appendingPathComponent(name) }
    func deleteImage(_ name: String) {
        guard let safe = CustomThemeCodec.cleanImageName(name) else { return }
        try? FileManager.default.removeItem(at: imageURL(safe))
    }

    /// Reduz a ≤ 1600 px (já de pé, pelo `imageOrientation`), grava em JPEG e mede a cor de risco.
    func saveImage(_ image: UIImage, id: String) -> (name: String, tone: UInt32)? {
        let side = Swift.max(image.size.width, image.size.height)
        guard side > 0 else { return nil }
        let k = Swift.min(1, CustomThemeCodec.maxImageSide / side)
        let size = CGSize(width: Swift.max(1, (image.size.width * k).rounded()), height: Swift.max(1, (image.size.height * k).rounded()))
        let format = UIGraphicsImageRendererFormat.default()
        format.scale = 1; format.opaque = true
        let scaled = UIGraphicsImageRenderer(size: size, format: format).image { _ in image.draw(in: CGRect(origin: .zero, size: size)) }
        guard let data = scaled.jpegData(compressionQuality: Self.jpegQuality) else { return nil }
        let name = "\(id)-\(Int64(Date().timeIntervalSince1970 * 1000)).jpg"
        do {
            try FileManager.default.createDirectory(at: Self.imageDirectory, withIntermediateDirectories: true)
            try data.write(to: imageURL(name), options: .atomic)
        } catch { return nil }
        return (name, Self.tone(scaled))
    }

    /// A cor de risco numa amostra de 32 × 32 (`ThemeContrast.brightSample`).
    private static func tone(_ image: UIImage) -> UInt32 {
        guard let cg = image.cgImage else { return 0xFF00_0000 }
        var bytes = [UInt8](repeating: 0, count: 32 * 32 * 4)
        let space = CGColorSpace(name: CGColorSpace.sRGB) ?? CGColorSpaceCreateDeviceRGB()
        // O contexto só escreve enquanto o ponteiro do buffer vale (dentro do bloco).
        let drawn = bytes.withUnsafeMutableBytes { buffer -> Bool in
            guard let context = CGContext(data: buffer.baseAddress, width: 32, height: 32, bitsPerComponent: 8, bytesPerRow: 32 * 4,
                                          space: space, bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue) else { return false }
            context.interpolationQuality = .medium
            context.draw(cg, in: CGRect(x: 0, y: 0, width: 32, height: 32))
            return true
        }
        guard drawn else { return 0xFF00_0000 }
        var pixels: [UInt32] = []
        pixels.reserveCapacity(32 * 32)
        for i in stride(from: 0, to: bytes.count, by: 4) {
            pixels.append(0xFF00_0000 | UInt32(bytes[i]) << 16 | UInt32(bytes[i + 1]) << 8 | UInt32(bytes[i + 2]))
        }
        return ThemeContrast.brightSample(pixels)
    }

    /// O .aureatheme de `theme` num arquivo temporário (para a folha de compartilhar).
    func exportFile(_ theme: CustomTheme) -> URL? {
        let image = theme.image.flatMap { try? Data(contentsOf: imageURL($0)) }?.base64EncodedString()
        guard let data = CustomThemeCodec.encodeFile(theme, imageBase64: image) else { return nil }
        let allowed = CharacterSet.alphanumerics.union(CharacterSet(charactersIn: " _-"))
        var safe = String(theme.name.unicodeScalars.filter { allowed.contains($0) }.map(Character.init)).trimmingCharacters(in: .whitespaces)
        if safe.isEmpty { safe = "Aurea" }
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("themes", isDirectory: true)
        let url = dir.appendingPathComponent("\(safe).\(CustomThemeCodec.fileExtension)")
        do {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            try data.write(to: url, options: .atomic)
        } catch { return nil }
        return url
    }

    /// Lê um .aureatheme (≤ 8 MB), regrava a imagem (só pixels) e ajusta o contraste.
    /// Não guarda: quem chama roda isto fora da linha principal e chama `save` nela.
    /// nil = arquivo inválido. `adjusted` = o contraste precisou de ajuste.
    func prepareImport(_ url: URL, taken: [String], fallbackName: String) -> (theme: CustomTheme, adjusted: Bool)? {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        if let size = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize, size > CustomThemeCodec.maxFileBytes { return nil }
        guard let data = try? Data(contentsOf: url), data.count <= CustomThemeCodec.maxFileBytes else { return nil }
        let id = CustomThemeCodec.newId(taken: taken)
        guard let decoded = CustomThemeCodec.decodeFile(data, newId: id, fallbackName: fallbackName) else { return nil }
        var theme = decoded.theme
        if let bytes = decoded.image, let image = UIImage(data: bytes), let saved = saveImage(image, id: id) {
            theme.image = saved.name; theme.imageTone = saved.tone
        }
        let safe = theme.legible()
        return (safe, safe != theme)
    }
}

// MARK: - Imagem de fundo

/// A imagem do tema em uso (só Home e Ajustes; o editor mantém o fundo sólido).
/// `active` vale assim que o tema tem imagem (as barras da Home ficam
/// transparentes na hora); o `UIImage` chega logo depois, decodificado fora da
/// linha principal. Par do `AureaBackdrop` do Android.
final class AureaBackdrop: ObservableObject {
    static let shared = AureaBackdrop()
    @Published private(set) var image: UIImage?
    @Published private(set) var blur = 0
    @Published private(set) var dim = 0
    @Published private(set) var active = false
    private var key: String?

    private init() {
        show(CustomThemeStore.shared.find(UserDefaults.standard.string(forKey: "aurea.theme")))
    }

    func show(_ theme: CustomTheme?) {
        guard let theme, let name = theme.image else { key = nil; active = false; image = nil; return }
        blur = theme.blur; dim = theme.dim; active = true
        if key == name && image != nil { return }
        key = name
        let url = CustomThemeStore.shared.imageURL(name)
        DispatchQueue.global(qos: .userInitiated).async { [weak self] in
            let loaded = UIImage(contentsOfFile: url.path)
            DispatchQueue.main.async { if self?.key == name { self?.image = loaded } }
        }
    }
}

/// O fundo das telas de fora do editor: a cor de sempre e, num tema próprio com
/// imagem, a imagem (preenchendo, desfocada e com o véu do fundo do tema). Sem
/// imagem é só a cor — idêntico ao de antes.
struct AureaThemeBackground: View {
    let base: Color
    @ObservedObject private var backdrop = AureaBackdrop.shared

    var body: some View {
        ZStack {
            base
            if let image = backdrop.image, backdrop.active {
                GeometryReader { g in
                    Image(uiImage: image).resizable().scaledToFill()
                        .frame(width: g.size.width, height: g.size.height).clipped()
                        .blur(radius: CGFloat(backdrop.blur), opaque: true)
                }
                AureaColors.background.opacity(Double(backdrop.dim) / 100)
            }
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }
}
