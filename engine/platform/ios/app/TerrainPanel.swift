import SwiftUI
import UIKit
import UniformTypeIdentifiers

// =============================================================================
// 1.1.5 TERRENO 3D (motor: scene3d/Terrain.hpp, EngineTerrain.cpp). Par do
// Android: TerrainState.kt + TerrainPanel.kt.
//
// A receita vai e volta como o array de `terrain_to_fields` (TerrainField).
// Gerar e assar leva de dezenas a centenas de ms: toda chamada ao motor roda
// numa fila serial fora da main thread. Arrastar um controle manda a receita
// com espera curta; a primeira chamada do arrasto abre o passo de desfazer e as
// seguintes vão com `continuing` (um gesto = um desfazer). A prévia ao vivo é o
// próprio palco.
//
// 1.2.0 (bloco B): Forma ganha tipos de água (oceano, lago, rio, lagoa,
// cachoeira, pântano) com ondas/espuma/cáusticas/areia molhada, a seção Neve e
// o Vento; Material ganha Superfície (qualidade, deslocamento, anti-repetição,
// normal de detalhe) e Pintar materiais (camada, pincel, máscara por altura/
// inclinação/curvatura). Tudo novo começa desligado. Par do TerrainPanel.kt.
// =============================================================================

/// Índices da receita (scene3d::terrain_field; os mesmos do TerrainField do Android).
enum TerrainField {
    static let preset = 0, noiseType = 1, scale = 2, octaves = 3, persistence = 4, lacunarity = 5, seed = 6, warp = 7
    static let size = 8, resolution = 9, maxHeight = 10, falloff = 11, exponent = 12, plateau = 13, terraces = 14
    static let terraceStrength = 15, hydraulic = 16, thermal = 17, talus = 18, water = 19, seaLevel = 20
    static let waterR = 21, waterOpacity = 24, blend = 25, secondType = 26, secondScale = 27, secondOctaves = 28
    static let secondPersistence = 29, secondSeed = 30, blendWeight = 31, blendMask = 32, blendMode = 33
    static let snowLine = 34, rockSlope = 35, shoreHeight = 36, curvature = 37, sharpness = 38, tiling = 39
    static let triplanar = 40, textureSize = 41, slot0 = 42, heightmapMix = 46, hasHeightmap = 47, hasSculpt = 48
    static let hasMask = 49, customMaps = 50, maxResolution = 51
    // 1.2.0 (bloco B): superfície, neve, vento, água e pintura de materiais.
    static let surfaceQuality = 52, displacement = 53, antiTiling = 54, detailNormal = 55
    static let snow = 56, snowDepth = 57, snowSlope = 58, snowDrift = 59, snowMelt = 60, snowSparkle = 61, snowSubsurface = 62
    static let windDir = 63, windStrength = 64
    static let waterType = 65, waveHeight = 66, waterClarity = 67, foam = 68, caustics = 69, wetShore = 70, flowSpeed = 71
    /// 72..75 máscara de cada camada pintada (0 nenhuma, 1 altura, 2 inclinação, 3 curvatura);
    /// 76..79 / 80..83 faixa 0..1; 84 só leitura: bit por camada pintada.
    static let paintMaskBy0 = 72, paintMin0 = 76, paintMax0 = 80, hasPaint = 84
    static let count = 85
}

/// Estado do gesto e dos toques do pincel, lido pela fila do terreno (fora da main thread).
private final class TerrainShared: @unchecked Sendable {
    let lock = NSLock()
    var gestureOpen = false
    var gestureCommitted = false
    var strokePoints: [Float] = []
    var strokeQueued = false
    func with<T>(_ body: () -> T) -> T { lock.lock(); defer { lock.unlock() }; return body() }
}

@MainActor final class TerrainModel: ObservableObject {
    static let shared = TerrainModel()

    /// Receita do terreno escolhido; vazia = a camada não é terreno.
    @Published private(set) var recipe: [Float] = []
    @Published private(set) var layer: Int64 = 0
    @Published private(set) var busy = false
    /// Sobe a cada mudança aplicada (a prévia de cima do pincel se refaz).
    @Published private(set) var revision = 0

    private let queue = DispatchQueue(label: "com.aurea.terrain", qos: .userInitiated)
    private let shared = TerrainShared()
    private var pending: Task<Void, Never>?
    private var running = 0
    weak var model: AureaModel?

    // --- leitura --------------------------------------------------------------
    func load(_ model: AureaModel, layer id: Int64) {
        self.model = model
        // Edição local ainda não aplicada: não troca pelo que o motor tem.
        if id == layer && (pending != nil || shared.with({ shared.gestureOpen })) { return }
        let values = (model.engine.terrain(forLayer: id) ?? []).map(\.floatValue)
        if values.count == TerrainField.count {
            if id != layer || values != recipe { recipe = values; layer = id }
        } else if !recipe.isEmpty || layer != 0 {
            recipe = []; layer = 0
        }
    }

    func value(_ field: Int) -> Float { recipe.indices.contains(field) ? recipe[field] : 0 }

    // --- criar ----------------------------------------------------------------
    /// + › 3D › Terreno 3D: cria com o preset, escolhe a camada e abre o painel na aba Forma.
    func add(_ model: AureaModel, preset: UInt32) {
        guard !busy else { return }
        self.model = model
        begin()
        let engine = model.engine
        let name = AureaText.t("terrain_layer")
        queue.async { [weak self] in
            let id = Int64(engine.addTerrain(preset, name: name))
            DispatchQueue.main.async {
                guard let self else { return }
                self.end()
                if id >= 0 {
                    model.select(layerId: id, openOptions: false)
                    self.load(model, layer: id)
                    Panel3DRequest.tab = .shape
                    model.openPanel(.layer3D)
                } else {
                    model.toast = AureaModel.preRenderErrorText(Int(-id))
                }
                model.refreshModel(force: true)
            }
        }
    }

    // --- editar -----------------------------------------------------------------
    func beginGesture() { shared.with { shared.gestureOpen = true; shared.gestureCommitted = false } }

    /// Fim do arrasto: o valor final vai no mesmo passo de desfazer.
    func endGesture() {
        shared.with { shared.gestureOpen = false }
        guard !recipe.isEmpty else { return }
        push(recipe, delay: 0)
    }

    /// Muda a receita. `lazy`: arrasto (o terreno acompanha em passos de 0,16 s).
    func set(lazy: Bool = false, _ change: (inout [Float]) -> Void) {
        guard layer != 0, recipe.count == TerrainField.count else { return }
        var next = recipe
        change(&next)
        recipe = next
        if !lazy { shared.with { shared.gestureCommitted = false } }
        push(next, delay: lazy ? 0.16 : 0)
    }

    func reseed(second: Bool = false) {
        set { $0[second ? TerrainField.secondSeed : TerrainField.seed] = Float(Int.random(in: 1...999_999)) }
    }

    private func push(_ values: [Float], delay: Double) {
        pending?.cancel()
        let id = layer
        guard let engine = model?.engine else { return }
        let numbers = values.map { NSNumber(value: $0) }
        let state = shared
        pending = Task { @MainActor [weak self] in
            if delay > 0 { try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000)) }
            guard !Task.isCancelled, let self else { return }
            self.pending = nil
            self.run {
                // Lido na fila, na hora de aplicar: o envio anterior do mesmo arrasto já abriu o desfazer.
                let continuing = state.with { state.gestureCommitted }
                let code = engine.setTerrain(id, values: numbers, continuing: continuing)
                if code == 0 { state.with { state.gestureCommitted = state.gestureOpen } }
                return code
            }
        }
    }

    /// Roda `work` na fila do terreno (uma chamada por vez) e refaz a tela. `work` devolve o Errc (0 = ok).
    private func run(_ work: @escaping @Sendable () -> Int32) {
        begin()
        queue.async { [weak self] in
            let code = work()
            DispatchQueue.main.async {
                guard let self else { return }
                self.finish(code)
            }
        }
    }
    private func finish(_ code: Int32) {
        end()
        if code != 0 && code != 25 { model?.toast = AureaModel.preRenderErrorText(Int(code)) }
        if code == 0 { revision += 1 }
        if let model {
            model.refreshModel(force: true)
            load(model, layer: layer != 0 ? layer : (model.primarySelection ?? 0))
        }
    }
    private func begin() { running += 1; busy = true }
    private func end() { running -= 1; busy = running > 0 }

    func applyPreset(_ preset: Int) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        shared.with { shared.gestureCommitted = false }
        run { engine.applyTerrainPreset(id, preset: UInt32(preset)) }
    }

    /// Pincel em UV (0..1). `phase`: 0 começo, 1 arrasto, 2 fim. Os toques do arrasto que
    /// chegam enquanto o motor trabalha se juntam no próximo envio.
    func sculpt(op: Int, u: Float, v: Float, radius: Float, strength: Float, phase: UInt32) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        let state = shared
        let skip = state.with { () -> Bool in
            state.strokePoints.append(contentsOf: [u, v])
            if phase == 1 && state.strokeQueued { return true }
            state.strokeQueued = true
            if phase == 0 { state.gestureOpen = true }
            return false
        }
        if skip { return }
        // A fila é serial: o pedido entra depois do anterior e leva os pontos juntados até lá.
        run {
            let points = state.with { () -> [NSNumber] in
                let taken = state.strokePoints.map { NSNumber(value: $0) }
                state.strokePoints.removeAll()
                state.strokeQueued = false
                return taken
            }
            let code = engine.terrainSculpt(id, op: UInt32(op), points: points, radius: radius, strength: strength, phase: phase)
            if phase == 2 { state.with { state.gestureOpen = false } }
            return code
        }
    }

    /// O traço acabou sem ponto final (outra camada foi escolhida no meio dele): volta a
    /// acompanhar o motor.
    func dropStroke() { shared.with { shared.gestureOpen = false } }

    /// 1.2.0 (F6): pincel de PINTURA de material na camada `slot` (0..3). Mesma fila e mesma
    /// junção de toques do esculpir; uma pincelada = um desfazer.
    func paint(slot: Int, erase: Bool, u: Float, v: Float, radius: Float, strength: Float, softness: Float, phase: UInt32) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        let state = shared
        let skip = state.with { () -> Bool in
            state.strokePoints.append(contentsOf: [u, v])
            if phase == 1 && state.strokeQueued { return true }
            state.strokeQueued = true
            if phase == 0 { state.gestureOpen = true }
            return false
        }
        if skip { return }
        run {
            let points = state.with { () -> [NSNumber] in
                let taken = state.strokePoints.map { NSNumber(value: $0) }
                state.strokePoints.removeAll()
                state.strokeQueued = false
                return taken
            }
            let code = engine.terrainPaint(id, slot: UInt32(slot), erase: erase, points: points, radius: radius, strength: strength,
                                           softness: softness, phase: phase)
            if phase == 2 { state.with { state.gestureOpen = false } }
            return code
        }
    }

    /// Prévia de cima (relevo sombreado) para a área do pincel.
    func preview(size: Int) async -> UIImage? {
        guard let engine = model?.engine, layer != 0 else { return nil }
        let id = layer
        let queue = self.queue
        return await withCheckedContinuation { (done: CheckedContinuation<UIImage?, Never>) in
            queue.async {
                guard let data = engine.terrainPreview(id, size: UInt32(size)), data.count == size * size * 4,
                      let provider = CGDataProvider(data: data as CFData),
                      let image = CGImage(width: size, height: size, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: size * 4,
                                          space: CGColorSpaceCreateDeviceRGB(),
                                          bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.premultipliedLast.rawValue),
                                          provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
                else { done.resume(returning: nil); return }
                done.resume(returning: UIImage(cgImage: image))
            }
        }
    }

    /// PNG 8/16 bits, JPEG ou RAW 16 bits, copiado sem recodificar (16 bits ficam 16 bits).
    func importHeightmap(_ url: URL) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        run {
            guard let path = TerrainModel.copyToProject(url) else { return 3 }
            return engine.setTerrainHeightmap(id, path: path)
        }
    }

    /// Exporta o mapa final (0 PNG 16 bits, 1 RAW 16 bits) e abre "Salvar em Arquivos".
    func exportHeightmap(format: UInt32) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        let file = FileManager.default.temporaryDirectory.appendingPathComponent("terreno.\(format == 0 ? "png" : "raw")")
        run {
            try? FileManager.default.removeItem(at: file)
            let code = engine.exportTerrainHeightmap(id, path: file.path, format: format)
            if code == 0 { DispatchQueue.main.async { TerrainExportPicker.present(file) } }
            return code
        }
    }

    /// Mapa PBR do usuário (`map` 0 cor base … 5 altura); nil tira.
    func setMaterialMap(slot: Int, map: Int, url: URL?) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        run {
            var path = ""
            if let url { guard let copied = TerrainModel.copyToProject(url) else { return 3 }; path = copied }
            return engine.setTerrainMaterialMap(id, slot: UInt32(slot), map: UInt32(map), path: path)
        }
    }

    /// 1.2.0 (F7): os 6 mapas do material do pacote no slot (cor, normal, rugosidade, metal, AO, altura).
    func applyPbrMaterial(slot: Int, _ m: PbrArchiveMaterial) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        run {
            var code: Int32 = 3
            for map in 0..<PbrArchiveMaterial.shapeMaps where map < m.maps.count && !m.maps[map].isEmpty {
                guard let copied = TerrainModel.copyToProject(URL(fileURLWithPath: m.maps[map])) else { continue }
                code = engine.setTerrainMaterialMap(id, slot: UInt32(slot), map: UInt32(map), path: copied)
            }
            return code
        }
    }

    /// Limpa: 0 escultura, 1 máscara, 2 mapa importado, 3 mapas PBR do usuário, 4 pintura de materiais.
    func reset(_ what: UInt32) {
        guard let engine = model?.engine, layer != 0 else { return }
        let id = layer
        run { engine.resetTerrain(id, what: what) }
    }

    /// Cópia fiel em Documents/terrenos (viaja com o projeto), nome pelo conteúdo.
    nonisolated static func copyToProject(_ url: URL) -> String? {
        let scoped = url.startAccessingSecurityScopedResource()
        defer { if scoped { url.stopAccessingSecurityScopedResource() } }
        guard let data = try? Data(contentsOf: url) else { return nil }
        let dir = AureaPaths.documents.appendingPathComponent("terrenos", isDirectory: true)
        let ext = url.pathExtension.isEmpty ? "png" : url.pathExtension.lowercased()
        var hash: UInt64 = 1469598103934665603
        for byte in data { hash = (hash ^ UInt64(byte)) &* 1099511628211 }
        let file = dir.appendingPathComponent(String(format: "%016llx", hash) + "." + ext)
        guard (try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)) != nil else { return nil }
        if !FileManager.default.fileExists(atPath: file.path) {
            guard (try? data.write(to: file, options: .atomic)) != nil else { return nil }
        }
        return file.path
    }
}

/// "Salvar em Arquivos" do mapa de altura exportado (cópia; o temporário fica).
@MainActor enum TerrainExportPicker {
    private static var delegate: Delegate?
    static func present(_ url: URL) {
        let windows = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.flatMap(\.windows)
        guard var presenter = (windows.first(where: \.isKeyWindow) ?? windows.first)?.rootViewController else { return }
        while let next = presenter.presentedViewController, !next.isBeingDismissed { presenter = next }
        let picker = UIDocumentPickerViewController(forExporting: [url], asCopy: true)
        let owner = Delegate()
        delegate = owner
        picker.delegate = owner
        picker.modalPresentationStyle = .fullScreen
        presenter.present(picker, animated: true)
    }
    @MainActor final class Delegate: NSObject, UIDocumentPickerDelegate {
        func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) {
            TerrainModel.shared.model?.toast = AureaText.t("terrain_exported")
            TerrainExportPicker.delegate = nil
        }
        func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) { TerrainExportPicker.delegate = nil }
    }
}

// =============================================================================
// Interface
// =============================================================================

private let terrainPresetKeys = ["terrain_preset_mountains", "terrain_preset_hills", "terrain_preset_dunes",
                                 "terrain_preset_canyon", "terrain_preset_islands", "terrain_preset_plains"]
private let terrainNoiseKeys = ["terrain_noise_perlin", "terrain_noise_ridged", "terrain_noise_voronoi"]
private let terrainMaterialKeys = ["terrain_mat_grass", "terrain_mat_rock", "terrain_mat_snow", "terrain_mat_sand",
                                   "terrain_mat_dirt", "terrain_mat_gravel"]
private let terrainSlotKeys = ["terrain_slot_ground", "terrain_slot_slope", "terrain_slot_peak", "terrain_slot_shore"]
private let terrainWaterTypeKeys = ["terrain_water_simple", "terrain_water_ocean", "terrain_water_lake", "terrain_water_river",
                                    "terrain_water_pond", "terrain_water_waterfall", "terrain_water_swamp"]
private let terrainQualityKeys = ["terrain_quality_low", "terrain_quality_medium", "terrain_quality_high"]
private let terrainPaintMaskKeys = ["terrain_mask_none", "terrain_mask_by_height", "terrain_mask_by_slope", "terrain_mask_by_curvature"]
private let terrainBrushKeys = ["terrain_brush_raise", "terrain_brush_lower", "terrain_brush_smooth", "terrain_brush_flatten",
                                "terrain_brush_paint", "terrain_brush_erase"]

/// Seção recolhível (o mesmo desenho do envSection do painel 3D).
private struct TerrainSection<Content: View>: View {
    let title: String
    var hint: String? = nil
    let id: String
    var on: Bool? = nil
    var onSwitch: ((Bool) -> Void)? = nil
    @ViewBuilder let content: () -> Content
    @State private var open = true
    @Environment(\.amParams) private var am
    /// Fluxo novo: as seções longas e menos usadas começam recolhidas (par do TerrainPanel.kt).
    private static var closed: Set<String> { ["terrain_shape", "terrain_erosion", "terrain_wind", "terrain_sculpt", "terrain_heightmap"] }
    var body: some View {
        if am {
            AnyView(AmCard(AureaText.t(title), id: id, startOpen: !Self.closed.contains(title), on: on, onSwitch: onSwitch, content: content))
        } else { AnyView(classic) }
    }
    private var classic: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 10) {
                CupertinoGlyph.text(CupertinoGlyph.ChevronRight, size: 12, color: AureaColors.muted)
                    .rotationEffect(.degrees(open ? 90 : 0))
                Text(AureaText.t(title)).font(.aurea(size: 14)).foregroundColor(AureaColors.text).lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if let on, let onSwitch {
                    Toggle(AureaText.t(title), isOn: Binding(get: { on }, set: { onSwitch($0) }))
                        .labelsHidden().tint(AureaColors.accent).accessibilityIdentifier("\(id).switch")
                }
            }
            .padding(.horizontal, 10).frame(height: 43)
            .background(AureaColors.panelFrameContent)
            .contentShape(Rectangle())
            .onTapGesture { withAnimation(.easeInOut(duration: 0.3)) { open.toggle() } }
            .accessibilityAddTraits([.isHeader, .isButton])
            if open && on != false {
                VStack(alignment: .leading, spacing: 0) {
                    if let hint {
                        Text(AureaText.t(hint)).font(.aurea(size: 12)).foregroundColor(AureaColors.muted)
                            .fixedSize(horizontal: false, vertical: true).padding(.bottom, 4)
                    }
                    content()
                }
                .padding(.horizontal, 10).padding(.vertical, 6)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
        }
        .padding(.bottom, 1)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier(id)
    }
}

private struct TerrainChips: View {
    @ObservedObject var terrain: TerrainModel
    let field: Int
    let keys: [String]
    let tag: String
    /// O nome da escolha (a linha do fluxo novo o leva dentro; fora dele fica o título em cima).
    var title: String
    @Environment(\.amParams) private var am
    var body: some View {
        if am {
            AmChoiceRow(label: AureaText.t(title), options: keys.map { AureaText.t($0) },
                        selected: keys.indices.first { abs(terrain.value(field) - Float($0)) < 0.01 } ?? -1, tag: tag) { i in
                terrain.set { $0[field] = Float(i) }
            }
        } else { classic }
    }
    private var classic: some View {
        ScrollView(.horizontal, showsIndicators: false) {
            HStack(spacing: 6) {
                ForEach(keys.indices, id: \.self) { i in
                    let value = Float(i)
                    T3DChip(label: AureaText.t(keys[i]), on: abs(terrain.value(field) - value) < 0.01) {
                        terrain.set { $0[field] = value }
                    }.accessibilityIdentifier("\(tag).\(i)")
                }
            }
        }
    }
}

private struct TerrainButton: View {
    let key: String
    let tag: String
    let action: () -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmNavRow(label: AureaText.t(key), tag: tag, chevron: false, action: action) } else { classic }
    }
    private var classic: some View {
        Button(action: action) {
            Text(AureaText.t(key)).font(.aurea(size: 13.5, weight: .semibold)).foregroundColor(AureaColors.accent)
                .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading).contentShape(Rectangle())
        }.buttonStyle(AureaPressStyle()).accessibilityIdentifier(tag)
    }
}

private struct TerrainTitle: View {
    let key: String
    @Environment(\.amParams) private var am
    var body: some View {
        if !am {
            Text(AureaText.t(key)).font(.aurea(size: 13, weight: .bold)).foregroundColor(AureaColors.muted).padding(.top, 8).padding(.bottom, 4)
        }
    }
}

/// Escolha solta do terreno (resolução, pincel, camada): fichas numa fileira ou a linha do fluxo novo.
private struct TerrainPick: View {
    let title: String
    let options: [String]
    let selected: Int
    let tag: String
    var tags: [String]? = nil
    let pick: (Int) -> Void
    @Environment(\.amParams) private var am
    var body: some View {
        if am { AmChoiceRow(label: AureaText.t(title), options: options, selected: selected, tag: tag, onPick: pick) } else {
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 6) {
                    ForEach(options.indices, id: \.self) { i in
                        T3DChip(label: options[i], on: selected == i) { pick(i) }
                            .accessibilityIdentifier("\(tag).\(tags?[i] ?? "\(i)")")
                    }
                }
            }
        }
    }
}

/// Linha de valor: `scale` converte a receita para a tela (ex.: 0..1 → %).
private struct TerrainRow: View {
    @ObservedObject var terrain: TerrainModel
    let key: String
    let field: Int
    let range: ClosedRange<Float>
    var unit = ""
    var decimals = 0
    let reset: Float
    var scale: Float = 1
    var step: Float = 0.5
    var integer = false
    var body: some View {
        T3DRow(label: AureaText.t(key), value: terrain.value(field) * scale, step: step, range: range, unit: unit, decimals: decimals,
               reset: reset * scale, rowTag: "terrain.\(field)", onStart: { terrain.beginGesture() },
               onValue: { v in terrain.set(lazy: true) { $0[field] = stored(v) } },
               onEnd: { terrain.endGesture() },
               onCommit: { v in terrain.set { $0[field] = stored(v) } })
            .accessibilityIdentifier("terrain.\(field)")
    }
    private func stored(_ v: Float) -> Float { integer ? (v / scale).rounded() : v / scale }
}

private struct TerrainBusyBar: View {
    @ObservedObject var terrain: TerrainModel
    var body: some View {
        if terrain.busy {
            ProgressView().progressViewStyle(.linear).tint(AureaColors.accent)
                .padding(.horizontal, 10).padding(.vertical, 4)
                .accessibilityLabel(AureaText.t("terrain_working"))
        }
    }
}

/// Aba Forma do painel 3D com um terreno: estilo, geração, forma, erosão, água, mistura,
/// esculpir e mapa de altura.
struct TerrainShapeView: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var terrain = TerrainModel.shared
    @Environment(\.amParams) private var am
    @State private var brush = 0
    @State private var radius: Float = 0.08
    @State private var strength: Float = 0.5

    init() {}

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            TerrainBusyBar(terrain: terrain)
            TerrainSection(title: "terrain_presets", id: "terrain.presets") {
                TerrainPick(title: "terrain_presets", options: terrainPresetKeys.map { AureaText.t($0) },
                            selected: Int(terrain.value(TerrainField.preset)), tag: "terrain.preset") { terrain.applyPreset($0) }
            }
            TerrainSection(title: "terrain_generation", id: "terrain.generation") {
                TerrainTitle(key: "terrain_noise")
                TerrainChips(terrain: terrain, field: TerrainField.noiseType, keys: terrainNoiseKeys, tag: "terrain.noise", title: "terrain_noise")
                TerrainRow(terrain: terrain, key: "terrain_scale", field: TerrainField.scale, range: 0.25...32, decimals: 2, reset: 3, step: 0.05)
                TerrainRow(terrain: terrain, key: "terrain_octaves", field: TerrainField.octaves, range: 1...10, reset: 6, step: 0.05, integer: true)
                TerrainRow(terrain: terrain, key: "terrain_persistence", field: TerrainField.persistence, range: 5...95, unit: "%", reset: 0.5, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_lacunarity", field: TerrainField.lacunarity, range: 1.5...3.5, decimals: 2, reset: 2, step: 0.02)
                TerrainRow(terrain: terrain, key: "terrain_warp", field: TerrainField.warp, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_seed", field: TerrainField.seed, range: 0...999_999, reset: 1, step: 5, integer: true)
                TerrainButton(key: "terrain_new_seed", tag: "terrain.reseed") { terrain.reseed() }
            }
            TerrainSection(title: "terrain_shape", id: "terrain.shape") {
                TerrainRow(terrain: terrain, key: "terrain_size", field: TerrainField.size, range: 1...100, unit: " m", decimals: 1, reset: 10, step: 0.1)
                TerrainRow(terrain: terrain, key: "terrain_max_height", field: TerrainField.maxHeight, range: 0.05...50, unit: " m", decimals: 2, reset: 2.5, step: 0.02)
                TerrainTitle(key: "terrain_resolution")
                let cap = terrain.value(TerrainField.maxResolution) > 0 ? terrain.value(TerrainField.maxResolution) : 512
                let sizes = [Float(64), 128, 256, 512].filter { $0 <= cap }
                TerrainPick(title: "terrain_resolution", options: sizes.map { "\(Int($0))²" },
                            selected: sizes.firstIndex(of: terrain.value(TerrainField.resolution)) ?? -1, tag: "terrain.resolution",
                            tags: sizes.map { "\(Int($0))" }) { i in terrain.set { $0[TerrainField.resolution] = sizes[i] } }
                TerrainRow(terrain: terrain, key: "terrain_falloff", field: TerrainField.falloff, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_exponent", field: TerrainField.exponent, range: 0.3...4, unit: "×", decimals: 2, reset: 1, step: 0.02)
                TerrainRow(terrain: terrain, key: "terrain_plateau", field: TerrainField.plateau, range: 0...100, unit: "%", reset: 1, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_terraces", field: TerrainField.terraces, range: 0...32, reset: 0, step: 0.1, integer: true)
                if terrain.value(TerrainField.terraces) >= 2 {
                    TerrainRow(terrain: terrain, key: "terrain_terrace_strength", field: TerrainField.terraceStrength, range: 0...100, unit: "%", reset: 0.7, scale: 100)
                }
            }
            TerrainSection(title: "terrain_erosion", hint: "terrain_erosion_hint", id: "terrain.erosion") {
                TerrainRow(terrain: terrain, key: "terrain_hydraulic", field: TerrainField.hydraulic, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_thermal", field: TerrainField.thermal, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_talus", field: TerrainField.talus, range: 10...70, unit: "°", reset: 35)
            }
            TerrainSection(title: "terrain_water", id: "terrain.water", on: terrain.value(TerrainField.water) >= 0.5,
                           onSwitch: { on in terrain.set { $0[TerrainField.water] = on ? 1 : 0 } }) {
                TerrainRow(terrain: terrain, key: "terrain_sea_level", field: TerrainField.seaLevel, range: 0...100, unit: "%", reset: 0.3, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_water_opacity", field: TerrainField.waterOpacity, range: 5...100, unit: "%", reset: 0.75, scale: 100)
                waterColorRow
                // 1.2.0 (F5): tipos de água (o motor troca a cor pela do tipo).
                TerrainTitle(key: "terrain_water_type")
                TerrainChips(terrain: terrain, field: TerrainField.waterType, keys: terrainWaterTypeKeys, tag: "terrain.waterType", title: "terrain_water_type")
                let type = Int(terrain.value(TerrainField.waterType))
                if type > 0 {
                    TerrainRow(terrain: terrain, key: "terrain_wave_height", field: TerrainField.waveHeight, range: 0...200, unit: "%", reset: 1, scale: 100)
                    TerrainRow(terrain: terrain, key: "terrain_water_clarity", field: TerrainField.waterClarity, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                    TerrainRow(terrain: terrain, key: "terrain_foam", field: TerrainField.foam, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                    TerrainRow(terrain: terrain, key: "terrain_caustics", field: TerrainField.caustics, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                    TerrainRow(terrain: terrain, key: "terrain_wet_shore", field: TerrainField.wetShore, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                    if type == 3 || type == 5 {
                        TerrainRow(terrain: terrain, key: "terrain_flow_speed", field: TerrainField.flowSpeed, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                    }
                }
            }
            // 1.2.0 (F4): neve que acumula no plano e escorrega das encostas. Num Group
            // (o VStack aceita no máximo 10 filhos diretos).
            Group {
            TerrainSection(title: "terrain_snow", hint: "terrain_snow_hint", id: "terrain.snow", on: terrain.value(TerrainField.snow) > 0,
                           onSwitch: { on in terrain.set { $0[TerrainField.snow] = on ? 0.6 : 0 } }) {
                TerrainRow(terrain: terrain, key: "terrain_snow_amount", field: TerrainField.snow, range: 1...100, unit: "%", reset: 0.6, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_snow_depth", field: TerrainField.snowDepth, range: 0...5, unit: " m", decimals: 2, reset: 0.1, step: 0.01)
                TerrainRow(terrain: terrain, key: "terrain_snow_slope", field: TerrainField.snowSlope, range: 10...80, unit: "°", reset: 40)
                TerrainRow(terrain: terrain, key: "terrain_snow_drift", field: TerrainField.snowDrift, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_snow_melt", field: TerrainField.snowMelt, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_snow_sparkle", field: TerrainField.snowSparkle, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_snow_subsurface", field: TerrainField.snowSubsurface, range: 0...100, unit: "%", reset: 0.5, scale: 100)
            }
            // Vento: montes de neve e ondas (só aparece com uma das duas ligada).
            if terrain.value(TerrainField.snow) > 0 || (terrain.value(TerrainField.water) >= 0.5 && terrain.value(TerrainField.waterType) >= 0.5) {
                TerrainSection(title: "terrain_wind", id: "terrain.wind") {
                    TerrainRow(terrain: terrain, key: "terrain_wind_dir", field: TerrainField.windDir, range: 0...359, unit: "°", reset: 45, step: 1)
                    TerrainRow(terrain: terrain, key: "terrain_wind_strength", field: TerrainField.windStrength, range: 0...100, unit: "%", reset: 0.4, scale: 100)
                }
            }
            }
            TerrainSection(title: "terrain_blend", id: "terrain.blend", on: terrain.value(TerrainField.blend) >= 0.5,
                           onSwitch: { on in terrain.set { $0[TerrainField.blend] = on ? 1 : 0 } }) {
                TerrainRow(terrain: terrain, key: "terrain_blend_weight", field: TerrainField.blendWeight, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                TerrainTitle(key: "terrain_blend_mask")
                TerrainChips(terrain: terrain, field: TerrainField.blendMask, keys: ["terrain_mask_uniform", "terrain_mask_height", "terrain_mask_painted"], tag: "terrain.mask", title: "terrain_blend_mask")
                TerrainTitle(key: "terrain_blend_mode")
                TerrainChips(terrain: terrain, field: TerrainField.blendMode, keys: ["terrain_mode_mix", "terrain_mode_add", "terrain_mode_max"], tag: "terrain.blendMode", title: "terrain_blend_mode")
                TerrainTitle(key: "terrain_second_noise")
                TerrainChips(terrain: terrain, field: TerrainField.secondType, keys: terrainNoiseKeys, tag: "terrain.secondNoise", title: "terrain_second_noise")
                TerrainRow(terrain: terrain, key: "terrain_scale", field: TerrainField.secondScale, range: 0.25...32, decimals: 2, reset: 3, step: 0.05)
                TerrainRow(terrain: terrain, key: "terrain_octaves", field: TerrainField.secondOctaves, range: 1...10, reset: 6, step: 0.05, integer: true)
                TerrainRow(terrain: terrain, key: "terrain_persistence", field: TerrainField.secondPersistence, range: 5...95, unit: "%", reset: 0.5, scale: 100)
                TerrainButton(key: "terrain_new_seed", tag: "terrain.reseed2") { terrain.reseed(second: true) }
            }
            TerrainSection(title: "terrain_sculpt", hint: "terrain_sculpt_hint", id: "terrain.sculpt") { sculptSection }
            TerrainSection(title: "terrain_heightmap", id: "terrain.heightmap") { heightmapSection }
        }
    }

    private func pickWaterColor() {
        let at = TerrainField.waterR
        terrain.beginGesture()
        model.colorSheet = ColorSheetRequest(title: AureaText.t("terrain_water_color"),
                                             initial: [terrain.value(at), terrain.value(at + 1), terrain.value(at + 2), 1],
                                             withAlpha: false,
                                             onChange: { r, g, b, _ in terrain.set(lazy: true) { $0[at] = r; $0[at + 1] = g; $0[at + 2] = b } },
                                             onDone: { terrain.endGesture() })
    }
    @ViewBuilder private var waterColorRow: some View {
        if am {
            let at = TerrainField.waterR
            AmColorRow(label: AureaText.t("terrain_water_color"), rgba: [terrain.value(at), terrain.value(at + 1), terrain.value(at + 2), 1],
                       tag: "terrain.waterColor", onTap: pickWaterColor)
        } else { classicWaterColor }
    }
    private var classicWaterColor: some View {
        let at = TerrainField.waterR
        return HStack(spacing: 0) {
            Text(AureaText.t("terrain_water_color")).font(.aurea(size: 13)).foregroundColor(AureaColors.text)
                .frame(maxWidth: .infinity, alignment: .leading)
            Button(action: pickWaterColor) {
                AureaColorSwatch(color: AureaColorSpace.color([terrain.value(at), terrain.value(at + 1), terrain.value(at + 2), 1]))
                    .frame(width: 30, height: 30).clipShape(RoundedRectangle(cornerRadius: 6))
            }.buttonStyle(AureaPressStyle()).accessibilityLabel(AureaText.t("terrain_water_color"))
        }.frame(height: 48)
    }

    @ViewBuilder private var sculptSection: some View {
        TerrainPick(title: "terrain_paint_brush", options: terrainBrushKeys.map { AureaText.t($0) }, selected: brush, tag: "terrain.brush") { brush = $0 }
        if brush >= 4 && (terrain.value(TerrainField.blend) < 0.5 || Int(terrain.value(TerrainField.blendMask)) != 2) {
            // A máscara só vale com "Misturar outro terreno" em "Onde pintar": liga os dois num toque.
            TerrainButton(key: "terrain_mask_painted", tag: "terrain.maskOn") {
                terrain.set { $0[TerrainField.blend] = 1; $0[TerrainField.blendMask] = 2 }
            }
        }
        T3DRow(label: AureaText.t("terrain_brush_size"), value: radius * 100, step: 0.2, range: 1...50, unit: "%", reset: 8,
               onStart: {}, onValue: { radius = $0 / 100 }, onEnd: {}, onCommit: { radius = $0 / 100 })
        T3DRow(label: AureaText.t("terrain_brush_strength"), value: strength * 100, step: 0.5, range: 1...100, unit: "%", reset: 50,
               onStart: {}, onValue: { strength = $0 / 100 }, onEnd: {}, onCommit: { strength = $0 / 100 })
        // 1.1.6: a área de pintar tinha a largura toda do painel (quadrada): num iPhone
        // ela enchia a tela do painel e o arrasto de pintar (DragGesture mínimo 0) pegava
        // todo toque — não dava mais para rolar. Agora ela tem no máximo
        // `TerrainSculptPad.maxSide` e sempre sobram faixas dos dois lados (e acima e
        // abaixo) onde o arrasto ROLA o painel. Dentro dela, um dedo continua pintando.
        TerrainSculptPad(terrain: terrain, radius: radius, tag: "terrain.sculptPad", labelKey: "terrain_sculpt_area") { u, v, phase in
            terrain.sculpt(op: brush, u: u, v: v, radius: radius, strength: strength, phase: phase)
        }
            .frame(maxWidth: TerrainSculptPad.maxSide)
            .padding(.horizontal, TerrainSculptPad.scrollGutter)
            .frame(maxWidth: .infinity)
            .padding(.vertical, 6)
        HStack(spacing: 12) {
            if terrain.value(TerrainField.hasSculpt) >= 0.5 {
                TerrainButton(key: "terrain_clear_sculpt", tag: "terrain.clearSculpt") { terrain.reset(0) }
            }
            if terrain.value(TerrainField.hasMask) >= 0.5 {
                TerrainButton(key: "terrain_clear_mask", tag: "terrain.clearMask") { terrain.reset(1) }
            }
        }
    }

    @ViewBuilder private var heightmapSection: some View {
        TerrainButton(key: "terrain_import", tag: "terrain.heightmap.import") {
            DocumentImportPicker.present(types: [.png, .image, .data]) { urls in
                if let url = urls?.first { terrain.importHeightmap(url) }
            }
        }
        TerrainButton(key: "terrain_export_png", tag: "terrain.heightmap.png") { terrain.exportHeightmap(format: 0) }
        TerrainButton(key: "terrain_export_raw", tag: "terrain.heightmap.raw") { terrain.exportHeightmap(format: 1) }
        if terrain.value(TerrainField.hasHeightmap) >= 0.5 {
            TerrainRow(terrain: terrain, key: "terrain_heightmap_mix", field: TerrainField.heightmapMix, range: 0...100, unit: "%", reset: 1, scale: 100)
            TerrainButton(key: "terrain_remove_heightmap", tag: "terrain.heightmap.remove") { terrain.reset(2) }
        }
    }
}

/// Área do pincel: o terreno visto de cima; arrastar manda os toques em UV com a fase
/// (0 começo, 1 arrasto, 2 fim). Usada pelo esculpir e pela pintura de materiais (1.2.0).
private struct TerrainSculptPad: View {
    /// Lado máximo da área (pt) e a faixa mínima livre de cada lado para rolar
    /// (par de `SculptPadMaxSide`/`SculptPadGutter` do TerrainPanel.kt).
    static let maxSide: CGFloat = 220
    static let scrollGutter: CGFloat = 48
    @ObservedObject var terrain: TerrainModel
    let radius: Float
    var tag = "terrain.sculptPad"
    var labelKey = "terrain_sculpt_area"
    let onStroke: (Float, Float, UInt32) -> Void
    @State private var image: UIImage?
    @State private var dragging = false
    @State private var cursor: CGPoint?
    /// Traço em curso: a camada dele e o último ponto (UV).
    @State private var stroke: (layer: Int64, u: Float, v: Float)?

    var body: some View {
        GeometryReader { geo in
            ZStack {
                AureaColors.surfaceHigh
                if let image { Image(uiImage: image).resizable().interpolation(.medium) }
                if let cursor {
                    Circle().stroke(Color.white, lineWidth: 1.5)
                        .frame(width: CGFloat(radius) * geo.size.width * 2, height: CGFloat(radius) * geo.size.width * 2)
                        .position(cursor)
                }
            }
            .contentShape(Rectangle())
            .gesture(DragGesture(minimumDistance: 0)
                .onChanged { value in
                    let (u, v) = uv(value.location, geo.size)
                    onStroke(u, v, dragging ? 1 : 0)
                    dragging = true
                    stroke = (stroke?.layer ?? terrain.layer, u, v)
                    cursor = value.location
                }
                .onEnded { value in
                    let (u, v) = uv(value.location, geo.size)
                    onStroke(u, v, 2)
                    dragging = false
                    stroke = nil
                    cursor = nil
                })
        }
        .onDisappear {
            // A área saiu no meio do traço: sem a fase 2 o gesto ficava aberto e o painel
            // parava de acompanhar o motor e o Desfazer.
            guard dragging, let last = stroke else { return }
            dragging = false; stroke = nil; cursor = nil
            if terrain.layer == last.layer { onStroke(last.u, last.v, 2) } else { terrain.dropStroke() }
        }
        .aspectRatio(1, contentMode: .fit)
        .clipShape(RoundedRectangle(cornerRadius: 10))
        .accessibilityElement()
        .accessibilityLabel(AureaText.t(labelKey))
        .accessibilityIdentifier(tag)
        .task(id: "\(terrain.layer):\(terrain.revision)") {
            if let fresh = await terrain.preview(size: 256) { image = fresh }
        }
    }

    private func uv(_ p: CGPoint, _ size: CGSize) -> (Float, Float) {
        guard size.width > 0, size.height > 0 else { return (0.5, 0.5) }
        return (Float(min(max(p.x / size.width, 0), 1)), Float(min(max(p.y / size.height, 0), 1)))
    }
}

/// Aba Material do painel 3D com um terreno: material de cada posição (chão, encosta,
/// pico, praia), mapas PBR próprios e as regras por altura, inclinação e curvatura.
struct TerrainMaterialView: View {
    @ObservedObject private var terrain = TerrainModel.shared
    @Environment(\.amParams) private var am

    init() {}

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            TerrainBusyBar(terrain: terrain)
            TerrainSection(title: "terrain_materials", id: "terrain.materials") {
                let bits = Int(terrain.value(TerrainField.customMaps))
                ForEach(terrainSlotKeys.indices, id: \.self) { slot in
                    if slot != 3 || terrain.value(TerrainField.water) >= 0.5 {
                        TerrainTitle(key: terrainSlotKeys[slot])
                        TerrainChips(terrain: terrain, field: TerrainField.slot0 + slot, keys: terrainMaterialKeys, tag: "terrain.slot\(slot)", title: terrainSlotKeys[slot])
                        slotMaps(slot, bits: bits)
                    }
                }
            }
            // 1.2.0 (F3): superfície (relevo do material, anti-repetição, detalhe) e qualidade.
            TerrainSection(title: "terrain_surface", hint: "terrain_surface_hint", id: "terrain.surface") {
                TerrainTitle(key: "terrain_quality")
                TerrainChips(terrain: terrain, field: TerrainField.surfaceQuality, keys: terrainQualityKeys, tag: "terrain.quality", title: "terrain_quality")
                if !am {
                    Text(AureaText.t("terrain_quality_hint")).font(.aurea(size: 12)).foregroundColor(AureaColors.muted)
                        .fixedSize(horizontal: false, vertical: true).padding(.bottom, 4)
                }
                TerrainRow(terrain: terrain, key: "terrain_displacement", field: TerrainField.displacement, range: 0...100, unit: "%", decimals: 0, reset: 0, scale: 100, step: 1)
                TerrainRow(terrain: terrain, key: "terrain_anti_tiling", field: TerrainField.antiTiling, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_detail_normal", field: TerrainField.detailNormal, range: 0...100, unit: "%", reset: 0, scale: 100)
            }
            // 1.2.0 (F6): pintar materiais em camadas.
            TerrainSection(title: "terrain_paint", hint: "terrain_paint_hint", id: "terrain.paint") {
                TerrainPaintSection(terrain: terrain)
            }
            TerrainSection(title: "panel_material", id: "terrain.rules") {
                if terrain.value(TerrainField.snowLine) <= 1 {
                    TerrainRow(terrain: terrain, key: "terrain_snow_line", field: TerrainField.snowLine, range: 0...100, unit: "%", reset: 0.72, scale: 100)
                }
                TerrainRow(terrain: terrain, key: "terrain_rock_slope", field: TerrainField.rockSlope, range: 5...85, unit: "°", reset: 32)
                if terrain.value(TerrainField.water) >= 0.5 {
                    TerrainRow(terrain: terrain, key: "terrain_shore_height", field: TerrainField.shoreHeight, range: 0...30, unit: "%", reset: 0.04, scale: 100)
                }
                TerrainRow(terrain: terrain, key: "terrain_curvature", field: TerrainField.curvature, range: -100...100, unit: "%", reset: 0.4, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_sharpness", field: TerrainField.sharpness, range: 0...100, unit: "%", reset: 0.5, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_tiling", field: TerrainField.tiling, range: 1...128, unit: "×", reset: 16, step: 0.2)
                triplanarRow
                TerrainTitle(key: "terrain_texture_size")
                TerrainPick(title: "terrain_texture_size", options: ["512", "1K", "2K"],
                            selected: [Float(512), 1024, 2048].firstIndex(of: terrain.value(TerrainField.textureSize)) ?? -1, tag: "terrain.texture",
                            tags: ["512", "1024", "2048"]) { i in terrain.set { $0[TerrainField.textureSize] = [512, 1024, 2048][i] } }
            }
        }
    }

    @ViewBuilder private var triplanarRow: some View {
        let on = terrain.value(TerrainField.triplanar) >= 0.5
        if am {
            AmToggleRow(label: AureaText.t("terrain_triplanar"), on: on, id: "terrain.triplanar") { next in
                terrain.set { $0[TerrainField.triplanar] = next ? 1 : 0 }
            }
        } else {
            Toggle(isOn: Binding(get: { on }, set: { next in terrain.set { $0[TerrainField.triplanar] = next ? 1 : 0 } })) {
                Text(AureaText.t("terrain_triplanar")).font(.aurea(size: 14, weight: .semibold)).foregroundColor(AureaColors.text)
            }
            .tint(AureaColors.accent).frame(minHeight: 48).accessibilityIdentifier("terrain.triplanar")
        }
    }

    /// Mapas PBR próprios (cor base, normal, rugosidade — os mesmos das texturas PBR).
    private func slotMaps(_ slot: Int, bits: Int) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(AureaText.t("terrain_custom_maps")).font(.aurea(size: 12)).foregroundColor(AureaColors.muted).padding(.top, 4).kitInset()
            HStack(spacing: 8) {
                ForEach(0..<3, id: \.self) { map in
                    let has = bits & (1 << (slot * 6 + map)) != 0
                    let key = ["pbr_base_color", "pbr_normal", "pbr_roughness"][map]
                    T3DChip(label: AureaText.t(key) + (has ? " ✓" : ""), on: has) {
                        if has { terrain.setMaterialMap(slot: slot, map: map, url: nil) }
                        else {
                            DocumentImportPicker.present(types: [.image]) { urls in
                                if let url = urls?.first { terrain.setMaterialMap(slot: slot, map: map, url: url) }
                            }
                        }
                    }.accessibilityIdentifier("terrain.slot\(slot).map\(map)")
                }
            }.kitInset()
            // 1.2.0 (F7): o pacote PBR em ZIP inteiro de uma vez (os 6 mapas do slot).
            PbrArchiveButton(tag: "terrain.slot\(slot).zip") { m in terrain.applyPbrMaterial(slot: slot, m) }
        }
    }
}

/// 1.2.0 (F6): pintar materiais — camada, pincel (tamanho, força, suavidade) e a máscara
/// da camada por altura, inclinação ou curvatura. Par do TerrainPaintSection do Android.
private struct TerrainPaintSection: View {
    @ObservedObject var terrain: TerrainModel
    @State private var slot = 1
    @State private var erase = false
    @State private var radius: Float = 0.08
    @State private var strength: Float = 0.5
    @State private var softness: Float = 0.5

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            TerrainTitle(key: "terrain_paint_layer")
            TerrainPick(title: "terrain_paint_layer", options: terrainSlotKeys.map { AureaText.t($0) }, selected: slot, tag: "terrain.paintLayer") { slot = $0 }
            TerrainPick(title: "terrain_paint", options: [AureaText.t("terrain_paint_brush"), AureaText.t("terrain_paint_erase")],
                        selected: erase ? 1 : 0, tag: "terrain.paintBrush") { erase = $0 == 1 }
            T3DRow(label: AureaText.t("terrain_brush_size"), value: radius * 100, step: 0.2, range: 1...50, unit: "%", reset: 8,
                   onStart: {}, onValue: { radius = $0 / 100 }, onEnd: {}, onCommit: { radius = $0 / 100 })
                .accessibilityIdentifier("terrain.paintSize")
            T3DRow(label: AureaText.t("terrain_brush_strength"), value: strength * 100, step: 0.5, range: 1...100, unit: "%", reset: 50,
                   onStart: {}, onValue: { strength = $0 / 100 }, onEnd: {}, onCommit: { strength = $0 / 100 })
                .accessibilityIdentifier("terrain.paintStrength")
            T3DRow(label: AureaText.t("terrain_brush_softness"), value: softness * 100, step: 0.5, range: 0...100, unit: "%", reset: 50,
                   onStart: {}, onValue: { softness = $0 / 100 }, onEnd: {}, onCommit: { softness = $0 / 100 })
                .accessibilityIdentifier("terrain.paintSoftness")
            TerrainSculptPad(terrain: terrain, radius: radius, tag: "terrain.paintPad", labelKey: "terrain_paint_area") { u, v, phase in
                terrain.paint(slot: slot, erase: erase, u: u, v: v, radius: radius, strength: strength, softness: softness, phase: phase)
            }
                .frame(maxWidth: TerrainSculptPad.maxSide)
                .padding(.horizontal, TerrainSculptPad.scrollGutter)
                .frame(maxWidth: .infinity)
                .padding(.vertical, 6)
            // A máscara da camada escolhida: só onde a altura/inclinação/curvatura está na faixa.
            Group {
            TerrainTitle(key: "terrain_paint_mask")
            TerrainChips(terrain: terrain, field: TerrainField.paintMaskBy0 + slot, keys: terrainPaintMaskKeys, tag: "terrain.paintMask", title: "terrain_paint_mask")
            if terrain.value(TerrainField.paintMaskBy0 + slot) >= 0.5 {
                TerrainRow(terrain: terrain, key: "terrain_paint_min", field: TerrainField.paintMin0 + slot, range: 0...100, unit: "%", reset: 0, scale: 100)
                TerrainRow(terrain: terrain, key: "terrain_paint_max", field: TerrainField.paintMax0 + slot, range: 0...100, unit: "%", reset: 1, scale: 100)
            }
            if Int(terrain.value(TerrainField.hasPaint)) != 0 {
                TerrainButton(key: "terrain_clear_paint", tag: "terrain.clearPaint") { terrain.reset(4) }
            }
            }
        }
    }
}

/// O glifo do Terreno 3D na grade do + › 3D: duas montanhas, a mais alta com neve no acento.
struct TerrainGlyph: View {
    var body: some View {
        Canvas { context, size in
            let k = min(size.width, size.height) / 30
            let c = CGPoint(x: size.width / 2, y: size.height / 2)
            let base = c.y + 9 * k
            func peak(_ left: CGFloat, _ top: CGFloat, _ right: CGFloat) -> Path {
                var p = Path()
                p.move(to: CGPoint(x: c.x + left * k, y: base))
                p.addLine(to: CGPoint(x: c.x + (left + right) / 2 * k, y: c.y + top * k))
                p.addLine(to: CGPoint(x: c.x + right * k, y: base))
                return p
            }
            let style = StrokeStyle(lineWidth: 1.6 * k, lineCap: .round, lineJoin: .round)
            context.stroke(peak(-13, -3, 3), with: .color(ShellColors.dockTileContent), style: style)
            context.stroke(peak(-5, -11, 13), with: .color(ShellColors.dockTileContent), style: style)
            var cap = Path()
            cap.move(to: CGPoint(x: c.x + 0.8 * k, y: c.y - 6 * k))
            cap.addLine(to: CGPoint(x: c.x + 4 * k, y: c.y - 11 * k))
            cap.addLine(to: CGPoint(x: c.x + 7.2 * k, y: c.y - 6 * k))
            cap.closeSubpath()
            context.fill(cap, with: .color(AureaColors.accent))
            var ground = Path()
            ground.move(to: CGPoint(x: c.x - 14 * k, y: base))
            ground.addLine(to: CGPoint(x: c.x + 14 * k, y: base))
            context.stroke(ground, with: .color(ShellColors.dockTileContent), style: style)
        }
        .accessibilityHidden(true)
    }
}
