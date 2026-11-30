import ImageIO
import SwiftUI
import UIKit

private enum TransitionFamily: String, CaseIterable, Decodable, Sendable {
    case camera, pan, glitch

    var labelKey: String {
        switch self {
        case .camera: return "om_add_camera"
        case .pan: return "cut_library_pan"
        case .glitch: return "cat_glitch"
        }
    }

    var glyph: Character {
        switch self {
        case .camera: return CupertinoGlyph.CameraFill
        case .pan: return CupertinoGlyph.ArrowLeftRight
        case .glitch: return CupertinoGlyph.Bolt
        }
    }
}

private struct TransitionPreset: Decodable, Identifiable, Sendable {
    let id: UInt32
    let legacyId: UInt32?
    let category: TransitionFamily
    let group: String
    let name: String
    let groupPt: String?
    let namePt: String?
    let duration: Double?

    var secondsPerSide: Double {
        guard let duration, duration.isFinite, duration > 0 else { return 0.5 }
        return duration
    }

    func label(portuguese: Bool) -> String { portuguese ? (namePt ?? name) : name }
    func section(portuguese: Bool) -> String { portuguese ? (groupPt ?? group) : group }

    static func load() -> [TransitionPreset] {
        guard let url = Bundle.main.url(forResource: "transition_catalog", withExtension: "json"),
              let data = try? Data(contentsOf: url) else { return [] }
        return (try? JSONDecoder().decode([TransitionPreset].self, from: data)) ?? []
    }
}

struct TransitionLayerInfo {
    let cut: EditCut
    let preset: UInt32
    let frames: UInt32
}

private struct LibraryCut {
    let outgoing: LayerItem
    let incoming: LayerItem

    var frame: Int64 { Int64(incoming.startFrame) }
    var target: EditCut { EditCut(outgoing: outgoing.id, incoming: incoming.id) }
}

private func resolveLibraryCut(rows: [LayerItem], selection: Set<Int64>, frame: Int64, fixed: EditCut?) -> LibraryCut? {
    let clips = rows.filter {
        ($0.kind == 1 || $0.kind == 2 || $0.kind == 12) &&
        $0.visible && !$0.locked && !$0.guide && !$0.adjustment && $0.startFrame < $0.endFrame
    }
    func pair(_ outgoing: LayerItem?, _ incoming: LayerItem?) -> LibraryCut? {
        guard let outgoing, let incoming, outgoing.endFrame == incoming.startFrame else { return nil }
        return LibraryCut(outgoing: outgoing, incoming: incoming)
    }
    func only(_ rows: [LayerItem]) -> LayerItem? { rows.count == 1 ? rows.first : nil }
    if let fixed {
        return pair(clips.first { $0.id == fixed.outgoing }, clips.first { $0.id == fixed.incoming })
    }
    if selection.count > 1 {
        guard selection.count == 2 else { return nil }
        let selected = clips.filter { selection.contains($0.id) }.sorted { $0.startFrame < $1.startFrame }
        return selected.count == 2 ? pair(selected[0], selected[1]) : nil
    }
    if let selection = selection.first {
        guard let clip = clips.first(where: { $0.id == selection }) else { return nil }
        if clip.trackId != 0 {
            let left = only(clips.filter { $0.trackId == clip.trackId && $0.endFrame == clip.startFrame })
            let right = only(clips.filter { $0.trackId == clip.trackId && $0.startFrame == clip.endFrame })
            let adjacent = [pair(left, clip), pair(clip, right)].compactMap { $0 }
                .sorted { abs($0.frame - frame) < abs($1.frame - frame) }
            if adjacent.count == 1 { return adjacent.first }
            if adjacent.count == 2 && abs(adjacent[0].frame - frame) != abs(adjacent[1].frame - frame) {
                return adjacent.first
            }
        }
        if Int64(clip.startFrame) == frame { return pair(only(clips.filter { Int64($0.endFrame) == frame }), clip) }
        if Int64(clip.endFrame) == frame { return pair(clip, only(clips.filter { Int64($0.startFrame) == frame })) }
        return nil
    }
    let outgoing = clips.filter { Int64($0.endFrame) == frame }
    let incoming = clips.filter { Int64($0.startFrame) == frame }
    let onTrack = Dictionary(grouping: incoming, by: \.trackId)
    let matches = outgoing.compactMap { clip in
        clip.trackId == 0 ? nil : pair(clip, only(onTrack[clip.trackId] ?? []))
    }
    return matches.isEmpty ? pair(only(outgoing), only(incoming)) : (matches.count == 1 ? matches.first : nil)
}

@MainActor
struct CutTransitionLibraryView: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.scenePhase) private var phase
    @FocusState private var searchFocused: Bool
    @StateObject private var previewClock = TransitionGridClock()
    let fixedCut: EditCut?
    let fixedAdjustment: Int64?
    let onDismiss: () -> Void
    let onApply: () -> Void

    @State private var presets: [TransitionPreset]?
    @State private var query = ""
    @State private var filter = LibraryFilter.all
    @State private var speed = PreviewSpeed.normal
    @State private var selectedID: UInt32?
    @State private var frame: Int64 = 0

    private enum LibraryFilter: Int {
        case all, camera, pan, glitch, distortionZoom

        static let displayed: [Self] = [.all, .camera, .distortionZoom, .pan, .glitch]

        var title: String {
            switch self {
            case .all: return AureaText.t("common_all")
            case .camera: return AureaText.t(TransitionFamily.camera.labelKey)
            case .distortionZoom: return AureaText.t("cut_library_distortion_zoom")
            case .pan: return AureaText.t(TransitionFamily.pan.labelKey)
            case .glitch: return AureaText.t(TransitionFamily.glitch.labelKey)
            }
        }

        func includes(_ preset: TransitionPreset) -> Bool {
            switch self {
            case .all: return true
            case .camera: return preset.category == .camera
            case .distortionZoom: return preset.group == "Distortion zoom"
            case .pan: return preset.category == .pan
            case .glitch: return preset.category == .glitch
            }
        }
    }

    private enum PreviewSpeed: Int, CaseIterable {
        case half, normal, double

        var label: String {
            switch self {
            case .half: return "½×"
            case .normal: return "1×"
            case .double: return "2×"
            }
        }

        var rate: Double {
            switch self {
            case .half: return 0.5
            case .normal: return 1
            case .double: return 2
            }
        }
    }

    private struct PresetSection: Identifiable {
        let id: String
        let title: String
        var rows: [TransitionPreset]
    }

    private var portuguese: Bool { AureaText.language.resolved == .pt }
    private var selected: TransitionPreset? { presets?.first { $0.id == selectedID } }

    init(fixedCut: EditCut? = nil, fixedAdjustment: Int64? = nil,
         onDismiss: @escaping () -> Void, onApply: @escaping () -> Void) {
        self.fixedCut = fixedCut
        self.fixedAdjustment = fixedAdjustment
        self.onDismiss = onDismiss
        self.onApply = onApply
    }

    private func targetCut(_ owner: TransitionLayerInfo?) -> LibraryCut? {
        if fixedAdjustment != nil && owner == nil { return nil }
        return resolveLibraryCut(rows: model.layers, selection: model.selection, frame: frame,
                                 fixed: owner?.cut ?? fixedCut)
    }

    private var sections: [PresetSection] {
        let terms = query.split(whereSeparator: \.isWhitespace).map(String.init)
        var results: [PresetSection] = []
        var sectionIndex: [String: Int] = [:]
        for preset in presets ?? [] {
            if !filter.includes(preset) { continue }
            let group = preset.section(portuguese: portuguese)
            let category = AureaText.t(preset.category.labelKey)
            let words = [preset.name, preset.namePt ?? "", preset.group, preset.groupPt ?? "", category]
            guard terms.allSatisfy({ term in words.contains { $0.localizedStandardContains(term) } }) else { continue }
            let id = preset.category.rawValue + "." + preset.group
            if let i = sectionIndex[id] {
                results[i].rows.append(preset)
            } else {
                sectionIndex[id] = results.count
                results.append(PresetSection(id: id, title: filter == .all ? "\(category) · \(group)" : group, rows: [preset]))
            }
        }
        return results
    }

    var body: some View {
        let owner = fixedAdjustment.flatMap { model.transitionLayerInfo($0) }
        let cut = targetCut(owner)
        let active = owner?.preset ?? cut.map { model.engine.cutTransition(into: $0.incoming.id) }
        let layerID = fixedAdjustment ?? cut.map { model.engine.cutTransitionLayer(into: $0.incoming.id) } ?? 0
        let locked = layerID != 0 && model.layers.contains { $0.id == layerID && $0.locked }
        return VStack(spacing: 0) {
            BrowserTopBar(title: AureaText.t("ae_transitions"), glyph: CupertinoGlyph.ChevronLeft,
                          description: AureaText.t("common_back"), tag: "transition.library.back", action: onDismiss)
            libraryControls
            Rectangle().fill(AureaColors.hairline).frame(height: 1)
            browser(active: active)
            footer(cut: cut, locked: locked)
        }
        .background(AureaColors.addPanel.ignoresSafeArea())
        .accessibilityIdentifier("transition.library")
        .onAppear {
            frame = model.playheadClock.frame
            if model.status.playing != 0 { model.pause() }
            updatePreviewClock()
        }
        .onDisappear { previewClock.pause() }
        .onChange(of: speed) { _ in updatePreviewClock() }
        .onChange(of: phase) { _ in updatePreviewClock() }
        .onChange(of: reduceMotion) { _ in updatePreviewClock() }
        .task {
            let loaded = await Task.detached(priority: .userInitiated) { TransitionPreset.load() }.value
            guard !Task.isCancelled else { return }
            presets = loaded
            if selectedID == nil {
                let owner = fixedAdjustment.flatMap { model.transitionLayerInfo($0) }
                let target = targetCut(owner)
                let applied = owner?.preset ?? target.map { model.engine.cutTransition(into: $0.incoming.id) }
                let preset = loaded.first { $0.id == applied || (applied != nil && $0.legacyId == applied) }
                selectedID = preset?.id
                let info = owner ?? target.flatMap { model.transitionLayerInfo(model.engine.cutTransitionLayer(into: $0.incoming.id)) }
                if let preset, let info, info.frames > 0 {
                    let choices: [PreviewSpeed] = [.normal, .half, .double]
                    speed = choices.min {
                        abs(Int64(model.cutTransitionFrames(preset.secondsPerSide / $0.rate)) - Int64(info.frames)) <
                        abs(Int64(model.cutTransitionFrames(preset.secondsPerSide / $1.rate)) - Int64(info.frames))
                    } ?? .normal
                }
            }
        }
    }

    private func updatePreviewClock() {
        previewClock.configure(running: phase == .active && !reduceMotion, rate: speed.rate)
    }

    private var libraryControls: some View {
        VStack(spacing: 8) {
            HStack(spacing: 8) {
                searchField
                speedControls
            }
            .padding(.horizontal, 14)
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(LibraryFilter.displayed, id: \.rawValue) { choice in
                        option(choice.title, tag: "transition.family.\(choice.rawValue)", active: filter == choice) {
                            searchFocused = false
                            filter = choice
                        }
                    }
                }
                .padding(.horizontal, 14)
            }
        }
        .padding(.top, 10)
        .padding(.bottom, 6)
    }

    private var speedControls: some View {
        HStack(spacing: 2) {
            ForEach(PreviewSpeed.allCases, id: \.rawValue) { choice in
                Button {
                    speed = choice
                } label: {
                    Text(choice.label)
                        .font(.aurea(size: 13, weight: .semibold))
                        .foregroundStyle(speed == choice ? AureaColors.accent : AureaColors.muted)
                        .frame(width: 44, height: 44)
                        .background {
                            if speed == choice { RoundedRectangle(cornerRadius: 8).fill(AureaColors.accentDim).padding(3) }
                        }
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityAddTraits(speed == choice ? .isSelected : [])
                .accessibilityIdentifier("transition.duration.\(choice.rawValue)")
            }
        }
        .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 10))
        .accessibilityElement(children: .contain)
        .accessibilityLabel(AureaText.t("edit_clip_speed"))
    }

    private func browser(active: UInt32?) -> some View {
        let available = sections
        return Group {
            if available.isEmpty {
                Group {
                    if presets == nil {
                        ProgressView().tint(AureaColors.accent)
                    } else {
                        Text(AureaText.t(presets?.isEmpty == true ? "cut_library_unavailable" : "cut_library_no_results"))
                            .font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                            .multilineTextAlignment(.center)
                    }
                }.frame(maxWidth: .infinity, maxHeight: .infinity).padding(16)
            } else {
                GeometryReader { grid in
                    let viewport = CGRect(origin: .zero, size: grid.size)
                    let columns = min(5, max(1, Int((grid.size.width - 18) / 146)))
                    let tracks = Array(repeating: GridItem(.flexible(minimum: 0), spacing: 10), count: columns)
                    ScrollViewReader { proxy in
                        ScrollView {
                            Color.clear.frame(height: 0).id("transition.grid.top")
                            LazyVGrid(columns: tracks, spacing: 10) {
                                ForEach(available) { section in
                                    Section {
                                        ForEach(section.rows) { item in
                                            preset(item, applied: item.id == active || (active != nil && item.legacyId == active),
                                                   viewport: viewport)
                                        }
                                    } header: {
                                        sectionHeading(section.title)
                                    }
                                }
                            }
                            .padding(.horizontal, 14)
                            .padding(.bottom, 16)
                        }
                        .coordinateSpace(name: TransitionGridPreview.viewportSpace)
                        .scrollDismissesKeyboard(.interactively)
                        .accessibilityIdentifier("transition.library.results")
                        .onAppear { if let selectedID { proxy.scrollTo(selectedID, anchor: .center) } }
                        .onChange(of: filter) { _ in proxy.scrollTo("transition.grid.top") }
                        .onChange(of: query) { _ in proxy.scrollTo("transition.grid.top") }
                    }
                }
            }
        }
    }

    private func sectionHeading(_ title: String) -> some View {
        HStack(spacing: 8) {
            Text(title)
                .font(.aurea(size: 14, weight: .semibold))
                .foregroundStyle(AureaColors.text)
            Rectangle().fill(AureaColors.hairline).frame(height: 1).accessibilityHidden(true)
        }
        .padding(.top, 12)
        .frame(maxWidth: .infinity, alignment: .leading)
        .accessibilityAddTraits(.isHeader)
    }

    private var searchField: some View {
        HStack(spacing: 8) {
            CupertinoGlyph.text(CupertinoGlyph.Search, size: 16, color: AureaColors.muted).accessibilityHidden(true)
            TextField(AureaText.t("common_search"), text: $query,
                      prompt: Text(AureaText.t("common_search")).foregroundColor(AureaColors.muted))
                .font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                .textInputAutocapitalization(.never).submitLabel(.search)
                .focused($searchFocused)
                .onSubmit { searchFocused = false }
                .accessibilityIdentifier("transition.library.search")
        }
        .padding(.horizontal, 12).frame(minHeight: 44)
        .background(AureaColors.surfaceHigh, in: RoundedRectangle(cornerRadius: 10))
    }

    private func preset(_ item: TransitionPreset, applied: Bool, viewport: CGRect) -> some View {
        let picked = item.id == selectedID
        let shape = RoundedRectangle(cornerRadius: 12)
        return Button {
            searchFocused = false
            selectedID = item.id
        } label: {
            VStack(alignment: .leading, spacing: 0) {
                TransitionGridPreview(presetID: item.id, glyph: item.category.glyph, viewport: viewport, clock: previewClock)
                    .overlay(alignment: .topTrailing) {
                        if applied || picked {
                            CupertinoGlyph.text(applied ? CupertinoGlyph.CheckmarkCircleFill : CupertinoGlyph.CircleFill,
                                                size: 15, color: picked ? AureaColors.accent : AureaColors.onImage)
                                .frame(width: 26, height: 26)
                                .background(AureaColors.imageScrim, in: Circle())
                                .padding(6)
                        }
                    }
                    .accessibilityHidden(true)
                Text(item.label(portuguese: portuguese))
                    .font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.text)
                    .multilineTextAlignment(.leading).lineLimit(2, reservesSpace: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.horizontal, 10).padding(.vertical, 8)
            }
            .background(picked ? AureaColors.accentDim : AureaColors.surfaceHigh)
            .clipShape(shape)
            .contentShape(shape)
            .overlay {
                shape.strokeBorder(picked ? AureaColors.accent : AureaColors.hairline, lineWidth: picked ? 2 : 1)
                    .allowsHitTesting(false)
            }
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityValue(applied ? AureaText.t("edt_cp_applied") : "")
        .accessibilityAddTraits(picked ? .isSelected : [])
        .accessibilityIdentifier("transition.preset.\(item.id)")
    }

    private func footer(cut: LibraryCut?, locked: Bool) -> some View {
        let enabled = cut != nil && selected != nil && !locked
        let status = cut.map { AureaText.t("edit_transition_between", $0.outgoing.name, $0.incoming.name) }
        return HStack(spacing: 12) {
            VStack(alignment: .leading, spacing: 3) {
                if let selected {
                    Text(selected.label(portuguese: portuguese))
                        .font(.aurea(size: 13, weight: .semibold)).foregroundStyle(AureaColors.text)
                        .lineLimit(1)
                        .accessibilityIdentifier("transition.library.selected")
                }
                Text(locked ? AureaText.t("editor_camada_bloqueada") : status ?? AureaText.t("cut_library_target"))
                    .font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                    .lineLimit(2)
                    .accessibilityIdentifier("transition.library.target")
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            Button {
                if let cut, let selected { apply(selected, to: cut) }
            } label: {
                Text(AureaText.t("cut_library_apply"))
                    .font(.aurea(size: 14, weight: .semibold))
                    .foregroundStyle(enabled ? AureaColors.onAccent : AureaColors.muted)
                    .multilineTextAlignment(.center)
                    .padding(.horizontal, 14).frame(minHeight: 44)
                    .background(enabled ? AureaColors.accent : AureaColors.chip,
                                in: RoundedRectangle(cornerRadius: 11))
            }
            .buttonStyle(AureaPressStyle())
            .disabled(!enabled)
            .accessibilityIdentifier("transition.library.apply")
        }
        .padding(.horizontal, 16).padding(.vertical, 10)
        .background(AureaColors.editorPanel.ignoresSafeArea(edges: .bottom))
        .overlay(alignment: .top) { Rectangle().fill(AureaColors.hairline).frame(height: 1) }
    }

    private func apply(_ item: TransitionPreset, to cut: LibraryCut) {
        let name = item.label(portuguese: portuguese)
        guard model.setCatalogCutTransition(cut.target, preset: item.id,
                                            secondsPerSide: item.secondsPerSide / speed.rate, name: name) else {
            model.toast = AureaText.t("cut_library_apply_failed")
            return
        }
        model.seek(toFrame: cut.frame)
        model.toast = AureaText.t("edit_transition_applied", name)
        onApply()
    }

    private func option(_ label: String, tag: String, active: Bool, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(label).font(.aurea(size: 13, weight: .semibold)).lineLimit(1)
                .foregroundStyle(active ? AureaColors.accent : AureaColors.text)
                .padding(.horizontal, 12).frame(minHeight: 44)
                .background(active ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 9))
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(active ? .isSelected : [])
        .accessibilityIdentifier(tag)
    }
}

struct CutTransitionLayerPresentation: ViewModifier {
    @ObservedObject var model: AureaModel

    func body(content: Content) -> some View {
        content.background(Color.clear.fullScreenCover(item: $model.transitionEditorTarget) { owner in
            CutTransitionLibraryView(fixedAdjustment: owner.id,
                                     onDismiss: { model.transitionEditorTarget = nil },
                                     onApply: { model.transitionEditorTarget = nil })
                .environmentObject(model)
        })
    }
}

private struct TransitionGridPreview: View {
    static let viewportSpace = "transition.library.viewport"

    let presetID: UInt32
    let glyph: Character
    let viewport: CGRect
    let clock: TransitionGridClock

    var body: some View {
        GeometryReader { tile in
            let frame = tile.frame(in: .named(Self.viewportSpace))
            let intersection = frame.intersection(viewport)
            let visible = !intersection.isNull && frame.height > 0 && intersection.width > 0
                && intersection.height >= min(24, frame.height * 0.25)
            ZStack {
                AureaColors.previewBackdrop
                CupertinoGlyph.text(glyph, size: 20, color: AureaColors.muted)
                TransitionSpriteTile(presetID: presetID, visible: visible, clock: clock)
                    .allowsHitTesting(false)
            }
        }
        .aspectRatio(16.0 / 9.0, contentMode: .fit)
    }
}

private final class TransitionSprite: NSObject {
    static let columns = 4
    static let frameWidth = 128
    static let frameHeight = 72

    let image: CGImage
    let frameCount: Int
    let fps: Double

    init(image: CGImage, frameCount: Int, fps: Double) {
        self.image = image
        self.frameCount = frameCount
        self.fps = fps
    }

    func rect(for frame: Int) -> CGRect {
        let x = (frame % Self.columns) * Self.frameWidth
        let y = (frame / Self.columns) * Self.frameHeight
        // Draw within each frame's pixel centers when the sampler enlarges it.
        return CGRect(x: (CGFloat(x) + 0.5) / CGFloat(image.width),
                      y: (CGFloat(y) + 0.5) / CGFloat(image.height),
                      width: CGFloat(Self.frameWidth - 1) / CGFloat(image.width),
                      height: CGFloat(Self.frameHeight - 1) / CGFloat(image.height))
    }
}

private enum TransitionGridArchive {
    static let queue = DispatchQueue(label: "com.aurea.transition-previews", qos: .userInitiated)
    private static let pack = Bundle.main.url(forResource: "transition_grid_previews", withExtension: "jpgpack")
    private static let index: [String: [UInt64]] = {
        guard let url = Bundle.main.url(forResource: "transition_grid_preview_index", withExtension: "json"),
              let data = try? Data(contentsOf: url) else { return [:] }
        return (try? JSONDecoder().decode([String: [UInt64]].self, from: data)) ?? [:]
    }()
    private static let cache: NSCache<NSNumber, TransitionSprite> = {
        let cache = NSCache<NSNumber, TransitionSprite>()
        cache.totalCostLimit = 8 * 1024 * 1024
        return cache
    }()

    static func sprite(for presetID: UInt32) -> TransitionSprite? {
        let key = NSNumber(value: presetID)
        if let hit = cache.object(forKey: key) { return hit }
        guard let entry = index[String(presetID)], entry.count == 4,
              let length = Int(exactly: entry[1]), length > 0, length <= 2 * 1024 * 1024,
              let frames = Int(exactly: entry[2]), (1...240).contains(frames),
              (1...60).contains(entry[3]), let pack else { return nil }
        do {
            let file = try FileHandle(forReadingFrom: pack)
            defer { try? file.close() }
            let size = try file.seekToEnd()
            guard entry[0] <= size, entry[1] <= size - entry[0] else { return nil }
            try file.seek(toOffset: entry[0])
            guard let data = try file.read(upToCount: length), data.count == length,
                  let source = CGImageSourceCreateWithData(data as CFData, nil),
                  let image = CGImageSourceCreateImageAtIndex(source, 0,
                      [kCGImageSourceShouldCacheImmediately: true] as CFDictionary) else { return nil }
            let rows = (frames + TransitionSprite.columns - 1) / TransitionSprite.columns
            guard image.width == TransitionSprite.columns * TransitionSprite.frameWidth,
                  image.height == rows * TransitionSprite.frameHeight else { return nil }
            let sprite = TransitionSprite(image: image, frameCount: frames, fps: Double(entry[3]))
            cache.setObject(sprite, forKey: key, cost: image.bytesPerRow * image.height)
            return sprite
        } catch {
            return nil
        }
    }
}

@MainActor
private final class TransitionGridClock: ObservableObject {
    @MainActor private final class LinkTarget: NSObject {
        weak var owner: TransitionGridClock?
        @objc func tick() { owner?.tick() }
    }

    private let tiles = NSHashTable<TransitionSpriteView>.weakObjects()
    private let target = LinkTarget()
    private var displayLink: CADisplayLink?
    private var previousTick: CFTimeInterval?
    private var running = false
    private var rate = 1.0
    private var elapsed = 0.0

    func configure(running: Bool, rate: Double) {
        advance()
        self.running = running
        self.rate = rate
        updateLink()
    }

    func pause() {
        configure(running: false, rate: rate)
    }

    func attach(_ tile: TransitionSpriteView) {
        tiles.add(tile)
        tile.drawFrame(at: elapsed)
        updateLink()
    }

    func detach(_ tile: TransitionSpriteView) {
        tiles.remove(tile)
        updateLink()
    }

    private func advance() {
        guard let previousTick else { return }
        let now = CACurrentMediaTime()
        elapsed += (now - previousTick) * rate
        self.previousTick = now
    }

    private func tick() {
        advance()
        let visible = tiles.allObjects
        for tile in visible { tile.drawFrame(at: elapsed) }
        if visible.isEmpty { updateLink() }
    }

    private func updateLink() {
        guard running, !tiles.allObjects.isEmpty else {
            displayLink?.invalidate()
            displayLink = nil
            previousTick = nil
            return
        }
        guard displayLink == nil else { return }
        target.owner = self
        let link = CADisplayLink(target: target, selector: #selector(LinkTarget.tick))
        link.preferredFramesPerSecond = 30
        link.add(to: .main, forMode: .common)
        displayLink = link
        previousTick = CACurrentMediaTime()
    }

    deinit { displayLink?.invalidate() }
}

private struct TransitionSpriteTile: UIViewRepresentable {
    let presetID: UInt32
    let visible: Bool
    let clock: TransitionGridClock

    func makeUIView(context: Context) -> TransitionSpriteView { TransitionSpriteView() }

    func updateUIView(_ view: TransitionSpriteView, context: Context) {
        view.configure(presetID: presetID, visible: visible, clock: clock)
    }

    static func dismantleUIView(_ view: TransitionSpriteView, coordinator: ()) {
        view.clear()
    }
}

private final class TransitionSpriteView: UIView {
    private weak var clock: TransitionGridClock?
    private var sprite: TransitionSprite?
    private var presetID: UInt32?
    private var requestsVisibility = false
    private var work: DispatchWorkItem?
    private var generation = 0
    private var lastFrame: Int?

    func configure(presetID: UInt32, visible: Bool, clock: TransitionGridClock) {
        let needsReset = self.presetID != presetID || self.clock !== clock
        if needsReset { clear() }
        self.presetID = presetID
        self.clock = clock
        guard needsReset || requestsVisibility != visible else { return }
        requestsVisibility = visible
        refresh()
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        refresh()
    }

    func drawFrame(at time: Double) {
        guard let sprite, let presetID else { return }
        // Offset each loop deterministically so nearby cards do not all cut at once.
        let offset = Int(presetID % 17) * sprite.frameCount / 17
        let frame = (Int(time * sprite.fps) + offset) % sprite.frameCount
        guard frame != lastFrame else { return }
        lastFrame = frame
        CATransaction.begin()
        CATransaction.setDisableActions(true)
        layer.contentsRect = sprite.rect(for: frame)
        CATransaction.commit()
    }

    func clear() {
        generation += 1
        work?.cancel()
        work = nil
        clock?.detach(self)
        sprite = nil
        lastFrame = nil
        layer.contents = nil
    }

    private func refresh() {
        guard window != nil, requestsVisibility, let presetID else { clear(); return }
        guard sprite == nil, work == nil else { return }
        let request = generation
        let item = DispatchWorkItem { [weak self] in
            let result = TransitionGridArchive.sprite(for: presetID)
            DispatchQueue.main.async { [weak self] in
                guard let self, self.generation == request else { return }
                self.work = nil
                guard let result else { return }
                self.sprite = result
                self.clock?.attach(self)
                self.layer.contentsGravity = .resize
                self.layer.contents = result.image
            }
        }
        work = item
        TransitionGridArchive.queue.async(execute: item)
    }
}
