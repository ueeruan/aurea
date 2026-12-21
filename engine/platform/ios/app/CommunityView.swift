import SwiftUI
import PhotosUI
import Photos
import UniformTypeIdentifiers
import ImageIO
import AVKit
import Combine

struct SocialProfile: Codable, Identifiable {
    var id: String
    var username: String
    var name: String
    var bio: String?
    var avatar: String?
    var verification: String
    var followers: Int?
    var following: Int?
    var posts: Int?
    var followed: Bool?
    var blocked: Bool?
    var banner: SocialBanner?
}
/// 1.1.5: banner do perfil. Imagem parada ou GIF; o servidor limita tamanho, duração e lados.
struct SocialBanner: Codable, Identifiable {
    var id: String; var kind: String; var name: String; var bytes: Int64; var animated: Bool?
    var asset: SocialAsset { SocialAsset(id: id, kind: kind, name: name, bytes: bytes) }
}
struct SocialAsset: Codable, Identifiable {
    var id: String; var kind: String; var name: String; var bytes: Int64
    var isMedia: Bool { kind == "image" || kind == "video" }
}
struct SocialPost: Codable, Identifiable {
    var id: String; var body: String; var createdAt: Double; var author: SocialProfile
    var asset: SocialAsset?; var likes: Int; var comments: Int; var liked: Bool
    var category: String?
    var media: SocialAsset?
    var highlighted: Bool?
}
private struct SocialComment: Codable, Identifiable {
    var id: String; var body: String; var createdAt: Double; var author: SocialProfile
    var replyName: String?
}
struct SocialPage<T: Decodable>: Decodable { var items: [T]; var cursor: String? }
struct SocialAccount: Decodable {
    var profile: SocialProfile; var canVerify: Bool?; var feedFilters: Bool?
    var activity: Bool?; var mediaPosts: Bool?
    var feed: SocialPage<SocialPost>?
    var profileMedia: Bool?; var highlights: [SocialPost]?
}
private struct SocialNotice: Decodable, Identifiable {
    var id: String; var post: String; var kind: String; var name: String; var createdAt: Double; var unread: Bool
    var title: String {
        switch kind {
        case "reply": return AureaText.t("social_activity_reply", name)
        case "announcement": return AureaText.t("social_activity_announcement", name)
        default: return AureaText.t("social_activity_comment", name)
        }
    }
}
private struct SocialActivityResponse: Decodable {
    var items: [SocialNotice]?; var unread: Int; var through: Int64?; var cursor: String?
}
private struct SocialLike: Decodable { var likes: Int; var liked: Bool }
private struct SocialDone: Decodable { var id: String?; var ok: Bool? }
struct SocialFailure: Error {
    var code: String
    var message: String { AureaText.t(code == "username_taken" ? "social_username_taken" : code == "profile_required" ? "social_profile_required" : code == "file_too_large" ? "social_file_limit" : code == "invalid_profile" ? "social_profile_hint" : code == "unauthorized" ? "social_session_error" : "social_error") }
}

actor SocialAPI {
    static let root = URL(string: "https://aurea-ai-discovery.aureaapp.workers.dev/api/community")!
    let token: String
    init(token: String) { self.token = token }
    static func query(_ value: String) -> String { value.addingPercentEncoding(withAllowedCharacters: .alphanumerics) ?? "" }
    static func assetURL(_ id: String) -> URL? { UUID(uuidString: id) == nil ? nil : root.appendingPathComponent("assets/\(id)") }
    static func mediaURL(_ id: String) -> URL? { UUID(uuidString: id) == nil ? nil : root.appendingPathComponent("media/\(id)") }
    static func shareText(_ post: SocialPost) -> String {
        let author = post.author.username.isEmpty ? post.author.name : "@\(post.author.username)"
        let link = post.media.flatMap { mediaURL($0.id) } ?? post.asset.flatMap { assetURL($0.id) }
        return [author, post.body, link?.absoluteString ?? ""].filter { !$0.isEmpty }.joined(separator: "\n\n")
    }
    private func request(_ path: String, _ method: String) -> URLRequest {
        var r = URLRequest(url: URL(string: Self.root.absoluteString + path)!, timeoutInterval: 60)
        r.httpMethod = method; r.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        r.setValue("application/json", forHTTPHeaderField: "Accept")
        return r
    }
    private func decode<T: Decodable>(_ data: Data, _ response: URLResponse, as type: T.Type) throws -> T {
        guard data.count <= 1024 * 1024, let http = response as? HTTPURLResponse else { throw SocialFailure(code: "invalid_response") }
        guard (200...299).contains(http.statusCode) else {
            let body = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
            throw SocialFailure(code: body?["error"] as? String ?? "community_unavailable")
        }
        return try JSONDecoder().decode(type, from: data)
    }
    func call<T: Decodable>(_ path: String, method: String = "GET", body: [String: Any]? = nil, as type: T.Type) async throws -> T {
        var r = request(path, method)
        if let body { r.httpBody = try JSONSerialization.data(withJSONObject: body); r.setValue("application/json", forHTTPHeaderField: "Content-Type") }
        let (data, response) = try await ContaAPI.boundedData(for: r, limit: 1_048_576)
        try Task.checkCancellation()
        return try decode(data, response, as: type)
    }
    /// Banner do perfil: só fica público quando o PUT /me aponta para ele.
    func uploadBanner(_ url: URL) async throws -> SocialAsset {
        try await upload(url, kind: "image", maxBytes: 5 * 1024 * 1024, options: "&purpose=banner")
    }
    /// O arquivo do banner, do disco quando já foi baixado (um id nunca muda de conteúdo).
    func bannerFile(_ banner: SocialBanner) async throws -> URL {
        guard UUID(uuidString: banner.id) != nil else { throw SocialFailure(code: "invalid_file") }
        let files = FileManager.default
        let dir = try files.url(for: .cachesDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
            .appendingPathComponent("community-banners", isDirectory: true)
        try files.createDirectory(at: dir, withIntermediateDirectories: true)
        let file = dir.appendingPathComponent(banner.id)
        if let size = (try? file.resourceValues(forKeys: [.fileSizeKey]))?.fileSize, Int64(size) == banner.bytes {
            try? files.setAttributes([.modificationDate: Date()], ofItemAtPath: file.path)
            return file
        }
        let temp = try await download(banner.asset)
        try? files.removeItem(at: file)
        do { try files.moveItem(at: temp, to: file) } catch { try? files.removeItem(at: temp); throw error }
        func used(_ url: URL) -> Date {
            (try? url.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate ?? .distantPast
        }
        let kept = (try? files.contentsOfDirectory(at: dir, includingPropertiesForKeys: [.contentModificationDateKey])) ?? []
        for old in kept.sorted(by: { used($0) > used($1) }).dropFirst(12) where old.lastPathComponent != banner.id {
            try? files.removeItem(at: old)
        }
        return file
    }
    func upload(_ url: URL, kind: String, maxBytes: Int? = nil, options: String = "") async throws -> SocialAsset {
        let bytes = (try url.resourceValues(forKeys: [.fileSizeKey])).fileSize ?? 0
        let isMedia = kind == "image" || kind == "video"
        let limit: Int
        switch kind {
        case "avatar": limit = 512 * 1024
        case "preset": limit = 1024 * 1024
        case "image": limit = 8 * 1024 * 1024
        case "video": limit = 90 * 1024 * 1024
        default: limit = 50 * 1024 * 1024
        }
        guard (1...(maxBytes ?? limit)).contains(bytes) else { throw SocialFailure(code: "file_too_large") }
        var r = request("/\(isMedia ? "media" : "assets")?kind=\(kind)&name=\(Self.query(url.lastPathComponent))\(options)", "POST")
        r.setValue("application/octet-stream", forHTTPHeaderField: "Content-Type"); r.setValue(String(bytes), forHTTPHeaderField: "Content-Length")
        let (data, response) = try await ContaAPI.session.upload(for: r, fromFile: url)
        return try decode(data, response, as: SocialAsset.self)
    }
    func download(_ asset: SocialAsset) async throws -> URL {
        let limit: Int64 = asset.kind == "video" ? 90 * 1024 * 1024 : asset.kind == "image" ? 8 * 1024 * 1024 : 50 * 1024 * 1024
        guard (1...limit).contains(asset.bytes), UUID(uuidString: asset.id) != nil else { throw SocialFailure(code: "invalid_file") }
        let file: URL
        let response: URLResponse
        if asset.isMedia {
            guard let url = Self.mediaURL(asset.id) else { throw SocialFailure(code: "invalid_file") }
            (file, response) = try await URLSession.shared.download(from: url)
        } else {
            (file, response) = try await ContaAPI.session.download(for: request("/assets/\(asset.id)", "GET"))
        }
        defer { try? FileManager.default.removeItem(at: file) }
        try Task.checkCancellation()
        guard (response as? HTTPURLResponse)?.statusCode == 200,
              (try file.resourceValues(forKeys: [.fileSizeKey])).fileSize == Int(asset.bytes) else {
            try? FileManager.default.removeItem(at: file); throw SocialFailure(code: "invalid_file")
        }
        let ext: String
        if asset.isMedia {
            let final = response.url
            guard final?.scheme == "https", final?.host == Self.root.host || final?.host == "media.aureaeditor.com" else {
                throw SocialFailure(code: "invalid_file")
            }
            switch (asset.kind, response.mimeType ?? "") {
            case ("image", "image/jpeg"): ext = "jpg"
            case ("image", "image/png"): ext = "png"
            case ("image", "image/gif"): ext = "gif"
            case ("video", "video/quicktime"): ext = "mov"
            case ("video", "video/mp4"): ext = "mp4"
            default: throw SocialFailure(code: "invalid_file")
            }
        } else { ext = asset.kind == "project" ? "aureaproj" : "json" }
        let target = FileManager.default.temporaryDirectory.appendingPathComponent("community-\(UUID().uuidString).\(ext)")
        try FileManager.default.moveItem(at: file, to: target)
        return target
    }
}

private enum SocialFeedTab: CaseIterable, Hashable {
    case all, following, official
    var title: String {
        switch self {
        case .all: return AureaText.t("social_all")
        case .following: return AureaText.t("social_following")
        case .official: return AureaText.t("social_official_tab")
        }
    }
}

private struct SocialChoice<Value: Hashable>: View {
    let label: String
    let options: [Value]
    let title: (Value) -> String
    @Binding var selection: Value
    var body: some View {
        Menu {
            Picker(label, selection: $selection) {
                ForEach(options, id: \.self) { option in Text(title(option)).tag(option) }
            }
        } label: {
            HStack(spacing: 6) {
                Text(title(selection)).lineLimit(1)
                AureaSymbol(systemName: "chevron.down").font(.caption)
            }.frame(minHeight: 44)
        }
        .accessibilityLabel(label)
        .accessibilityValue(title(selection))
    }
}

private enum SocialFeedSort: String, CaseIterable {
    case newest, popular, oldest
    var title: String {
        switch self {
        case .newest: return AureaText.t("social_sort_newest")
        case .popular: return AureaText.t("social_sort_popular")
        case .oldest: return AureaText.t("social_sort_oldest")
        }
    }
}

private enum SocialCategory: String, CaseIterable {
    case all, text, showcase, project, preset, announcement
    var title: String {
        switch self {
        case .all: return AureaText.t("social_all_categories")
        case .text: return AureaText.t("social_category_text")
        case .showcase: return AureaText.t("social_category_showcase")
        case .project: return AureaText.t("social_category_project")
        case .preset: return AureaText.t("social_category_preset")
        case .announcement: return AureaText.t("social_category_announcement")
        }
    }
}

@MainActor
private final class SocialState: ObservableObject {
    @Published var me: SocialProfile?
    @Published var profile: SocialProfile?
    @Published var canVerify = false
    @Published var feed: [SocialPost] = []
    @Published var cursor: String?
    @Published var feedTab: SocialFeedTab = .all
    @Published var feedSort: SocialFeedSort = .newest
    @Published var feedCategory: SocialCategory = .all
    @Published var feedFilters = false
    @Published var activityAvailable = false
    @Published var mediaPosts = false
    @Published var unread = 0
    /// 1.1.5: banner e destaques. O servidor antigo não manda a marca: os controles somem.
    @Published var profileMedia = false
    @Published var highlights: [SocialPost] = []
    @Published var busy = false
    @Published var error: String?
    /// Omega home: sem rede (URLError de conexão) = o estado sem rede da referência.
    @Published var offline = false
    var api = SocialAPI(token: "")
    var ownMode = false
    private var generation = UUID()
    private func requireCurrent(_ request: UUID) throws {
        try Task.checkCancellation()
        if request != generation { throw CancellationError() }
    }
    func fail(_ error: Error) {
        let codes: [URLError.Code] = [.notConnectedToInternet, .timedOut, .cannotFindHost, .cannotConnectToHost,
                                      .networkConnectionLost, .dnsLookupFailed, .dataNotAllowed, .internationalRoamingOff]
        offline = (error as? URLError).map { codes.contains($0.code) } ?? false
        self.error = (error as? SocialFailure)?.message ?? AureaText.t("social_error")
    }
    /// Puxar para atualizar (`.refreshable`): espera o trabalho terminar.
    func pullRefresh() async {
        guard !busy else { return }
        let request = generation
        busy = true; error = nil
        defer { if generation == request { busy = false } }
        do { try await refresh(); if generation == request { offline = false } }
        catch { if !Task.isCancelled && generation == request { fail(error) } }
    }
    func run(_ action: @escaping () async throws -> Void) {
        guard !busy else { return }
        let request = generation
        busy = true; error = nil
        Task {
            defer { if generation == request { busy = false } }
            do { try requireCurrent(request); try await action(); if generation == request { offline = false } }
            catch { if !Task.isCancelled && generation == request { fail(error) } }
        }
    }
    func start(_ session: ContaSessao?, own: Bool) async {
        let request = UUID(); generation = request
        api = SocialAPI(token: session?.token ?? ""); ownMode = own; profile = nil; me = nil
        feed = []; cursor = nil; feedTab = .all; feedSort = .newest; feedCategory = .all; feedFilters = false
        activityAvailable = false; mediaPosts = false; unread = 0; profileMedia = false; highlights = []
        busy = true; error = nil
        defer { if generation == request { busy = false } }
        do { try await refresh(initial: !own); offline = false } catch { if !Task.isCancelled && generation == request { fail(error) } }
    }
    func refresh(initial: Bool = false) async throws {
        let request = generation
        let own = (ownMode && profile == nil) || (profile != nil && profile?.id == me?.id)
        let account = try await api.call(initial ? "/me?includeFeed=1" : own ? "/me?highlights=1" : "/me", as: SocialAccount.self)
        try requireCurrent(request)
        me = account.profile; canVerify = account.canVerify == true; feedFilters = account.feedFilters == true
        activityAvailable = account.activity == true; mediaPosts = account.mediaPosts == true
        if !feedFilters && feedTab == .official { feedTab = .all }
        profileMedia = account.profileMedia == true
        if own { profile = me; highlights = account.highlights ?? [] }
        else if let id = profile?.id { try await loadProfile(id) }
        if initial, let page = account.feed { feed = page.items; cursor = page.cursor }
        else { try await loadFeed() }
    }
    func loadFeed(more: Bool = false) async throws {
        let request = generation
        var suffix = "?following=\(feedTab == .following && profile == nil ? 1 : 0)"
        if activityAvailable { suffix += "&compact=1" }
        if let profile { suffix += "&user=\(profile.id)" }
        if feedFilters && profile == nil {
            suffix += "&sort=\(feedSort.rawValue)"
            let category = feedTab == .official ? .announcement : feedCategory
            if category != .all { suffix += "&category=\(category.rawValue)" }
        }
        if more, let cursor { suffix += "&cursor=\(SocialAPI.query(cursor))" }
        let result = try await api.call("/posts\(suffix)", as: SocialPage<SocialPost>.self)
        try requireCurrent(request)
        let displayed = more ? Set(feed.map(\.id)) : []
        feed = more ? feed + result.items.filter { !displayed.contains($0.id) } : result.items
        cursor = result.cursor
    }
    func pollActivity() async {
        let request = generation
        while !Task.isCancelled && request == generation {
            do {
                let status = try await api.call("/notifications?summary=1", as: SocialActivityResponse.self)
                try requireCurrent(request)
                unread = status.unread
            } catch { if Task.isCancelled { return } }
            do { try await Task.sleep(nanoseconds: 45_000_000_000) } catch { return }
        }
    }
    func updateComments(_ id: String, delta: Int) {
        if let index = feed.firstIndex(where: { $0.id == id }) {
            feed[index].comments = max(0, feed[index].comments + delta)
        }
    }
    func resetFeed() async throws {
        feed = []; cursor = nil
        try await loadFeed()
    }
    private func loadProfile(_ id: String) async throws {
        let request = generation
        let result = try await api.call("/profiles/\(id)?highlights=1", as: SocialAccount.self)
        try requireCurrent(request)
        profile = result.profile; highlights = result.highlights ?? []
    }
    func open(_ id: String) async throws {
        try await loadProfile(id)
        try await resetFeed()
    }
    /// Volta do perfil aberto para o próprio (aba Perfil) ou para o feed.
    func leaveProfile() async throws {
        if ownMode, let me { try await loadProfile(me.id) } else { profile = nil; highlights = [] }
        try await resetFeed()
    }
    func block(_ p: SocialProfile) async throws {
        let request = generation
        let blocked = p.blocked == true
        let result = try await api.call("/profiles/\(p.id)/block", method: blocked ? "DELETE" : "PUT", as: SocialAccount.self).profile
        try requireCurrent(request)
        if blocked { try await loadProfile(p.id) } else { profile = result; highlights = [] }
        try await loadFeed()
    }
    /// Põe ou tira um post próprio da fileira "Destaques" do perfil (até 3).
    func highlight(_ post: SocialPost) async throws -> Bool {
        let request = generation
        let add = post.highlighted != true
        _ = try await api.call("/posts/\(post.id)/highlight", method: add ? "PUT" : "DELETE", as: SocialDone.self)
        try requireCurrent(request)
        if let i = feed.firstIndex(where: { $0.id == post.id }) { feed[i].highlighted = add }
        highlights.removeAll { $0.id == post.id }
        if add { var pinned = post; pinned.highlighted = true; highlights.insert(pinned, at: 0) }
        return add
    }
    func follow(_ p: SocialProfile) async throws {
        let request = generation
        let result = try await api.call("/profiles/\(p.id)/follow", method: p.followed == true ? "DELETE" : "PUT", as: SocialAccount.self).profile
        try requireCurrent(request)
        profile = result
    }
    func like(_ post: SocialPost) async throws {
        let request = generation
        let result = try await api.call("/posts/\(post.id)/like", method: post.liked ? "DELETE" : "PUT", as: SocialLike.self)
        try requireCurrent(request)
        if let i = feed.firstIndex(where: { $0.id == post.id }) { feed[i].liked = result.liked; feed[i].likes = result.likes }
        if let i = highlights.firstIndex(where: { $0.id == post.id }) { highlights[i].liked = result.liked; highlights[i].likes = result.likes }
    }
}

private let socialBadges = [("blue", "social_badge_blue"), ("green", "social_badge_green"), ("gold", "social_badge_gold"), ("", "social_badge_none")]
let socialReportReasons = [
    ("spam", "mod_reason_spam"), ("nudity", "mod_reason_nudity"), ("violence", "mod_reason_violence"),
    ("hate", "mod_reason_hate"), ("harassment", "mod_reason_harassment"), ("illegal", "mod_reason_illegal"),
    ("copyright", "mod_reason_copyright"), ("other", "mod_reason_other"),
]
struct SocialBadge: View {
    let value: String
    var body: some View {
        if let option = socialBadges.first(where: { $0.0 == value && !value.isEmpty }) {
            CupertinoGlyph.text(CupertinoGlyph.CheckmarkSeal, size: 19,
                color: value == "blue" ? Color(red: 0.44, green: 0.72, blue: 1) : value == "green" ? Color(red: 0.42, green: 0.86, blue: 0.67) : Color(red: 1, green: 0.82, blue: 0.42))
                .frame(width: 22, height: 22).accessibilityLabel(AureaText.t(option.1))
        }
    }
}
struct SocialAvatar: View {
    let profile: SocialProfile
    let size: CGFloat
    var body: some View {
        ZStack {
            Circle().fill(AureaColors.lightAccentInk.opacity(0.14))
            let initial = String((profile.name.isEmpty ? profile.username : profile.name).prefix(1)).uppercased()
            Text(initial.isEmpty ? "A" : initial)
                .font(.system(size: size * 0.42, weight: .bold)).foregroundStyle(AureaColors.lightAccentInk)
            if let id = profile.avatar, let url = SocialAPI.assetURL(id) {
                AsyncImage(url: url) { image in image.resizable().scaledToFill() } placeholder: { Color.clear }
            }
        }.frame(width: size, height: size).clipShape(Circle()).accessibilityHidden(true)
    }
}

private struct SocialAuthor: View {
    let profile: SocialProfile
    var large = false
    var compact = false
    var body: some View {
        HStack(spacing: 12) {
            SocialAvatar(profile: profile, size: large ? 64 : compact ? 32 : 44)
            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 4) {
                    Text(profile.name.isEmpty ? AureaText.t("social_profile") : profile.name)
                        .font((compact ? Font.caption : Font.body).weight(.semibold)).lineLimit(1)
                    SocialBadge(value: profile.verification)
                }
                Text(profile.username.isEmpty ? AureaText.t("social_profile_required") : "@\(profile.username)")
                    .font(compact ? .caption2 : .caption).foregroundStyle(AureaColors.lightTextMuted).lineLimit(1)
            }
            Spacer(minLength: 0)
        }.frame(minHeight: 48).foregroundStyle(AureaColors.lightText).contentShape(Rectangle())
    }
}

@MainActor
struct SocialPostMedia: View {
    let asset: SocialAsset
    let api: SocialAPI
    var detail = false
    /// Miniatura da grade do perfil: imagem menor e a legenda como rótulo.
    var small = false
    var caption: String? = nil
    var onOpen: () -> Void = {}
    @State private var image: UIImage?
    @State private var player: AVPlayer?
    @State private var failed = false
    private static let images: NSCache<NSString, UIImage> = {
        let cache = NSCache<NSString, UIImage>()
        cache.totalCostLimit = 16 * 1024 * 1024
        return cache
    }()
    private var label: String { caption ?? AureaText.t(asset.kind == "video" ? "social_play_video" : "social_open_post") }
    private var poster: some View {
        let ratio = detail ? image.map { min(1.8, max(0.8, $0.size.width / max(1, $0.size.height))) } ?? 1.78 : 1
        return GeometryReader { geometry in
            ZStack {
                AureaColors.lightAccentInk.opacity(0.10)
                if let image {
                    Image(uiImage: image).resizable()
                        .aspectRatio(contentMode: detail ? .fit : .fill).frame(width: geometry.size.width, height: geometry.size.height)
                } else if asset.kind == "image" {
                    AureaSymbol(systemName: "photo").foregroundStyle(AureaColors.lightTextMuted)
                }
                if asset.kind == "video" {
                    AureaSymbol(systemName: "play.fill").font(.system(size: small ? 11 : 20, weight: AureaIconWeight.symbol))
                        .foregroundStyle(.white).frame(width: small ? 28 : 52, height: small ? 28 : 52)
                        .background(.black.opacity(0.62), in: Circle()).accessibilityHidden(true)
                }
            }.clipped()
        }
        .aspectRatio(ratio, contentMode: .fit)
    }
    var body: some View {
        Group {
            if detail && asset.kind == "video" {
                if failed { Text(AureaText.t("social_media_error")).foregroundStyle(AureaColors.lightTextMuted) }
                else if let player, let item = player.currentItem {
                    VideoPlayer(player: player).aspectRatio(16.0 / 9, contentMode: .fit)
                        .onReceive(item.publisher(for: \.status)) { status in
                            if status == .failed { failed = true }
                        }
                } else { ProgressView().frame(maxWidth: .infinity, minHeight: 100) }
            } else if detail {
                poster.accessibilityLabel(asset.name)
            } else {
                Button(action: onOpen) { poster.contentShape(Rectangle()) }.buttonStyle(.plain).accessibilityLabel(label)
                    .accessibilityHint(small ? AureaText.t("social_open_post") : "")
            }
        }
        .clipShape(RoundedRectangle(cornerRadius: detail ? 14 : 0))
        .task(id: asset.id) {
            guard let url = SocialAPI.mediaURL(asset.id) else { return }
            if asset.kind == "video" {
                if detail {
                    let playback = AVPlayer(url: url)
                    player = playback
                    playback.play()
                } else if (1...(90 * 1024 * 1024)).contains(asset.bytes) {
                    let side = small ? 360 : 720
                    let key = "video:\(asset.id):\(side)" as NSString
                    if let cached = Self.images.object(forKey: key) { image = cached; return }
                    let generator = AVAssetImageGenerator(asset: AVURLAsset(url: url))
                    generator.appliesPreferredTrackTransform = true
                    generator.maximumSize = CGSize(width: side, height: side)
                    guard let frame = try? await generator.image(at: .zero), !Task.isCancelled else { return }
                    let decoded = UIImage(cgImage: frame.image)
                    Self.images.setObject(decoded, forKey: key, cost: frame.image.bytesPerRow * frame.image.height)
                    image = decoded
                }
            } else if asset.kind == "image" {
                let side = detail ? 1440 : small ? 360 : 840
                let key = "\(asset.id):\(side)" as NSString
                if let cached = Self.images.object(forKey: key) { image = cached; return }
                do {
                    let file = try await api.download(asset)
                    defer { try? FileManager.default.removeItem(at: file) }
                    let pixels = await Task.detached(priority: .utility) {
                        guard let source = CGImageSourceCreateWithURL(file as CFURL, nil) else { return nil as CGImage? }
                        return CGImageSourceCreateThumbnailAtIndex(source, 0, [
                            kCGImageSourceCreateThumbnailFromImageAlways: true,
                            kCGImageSourceCreateThumbnailWithTransform: true,
                            kCGImageSourceThumbnailMaxPixelSize: side,
                        ] as CFDictionary)
                    }.value
                    guard !Task.isCancelled, let pixels else { return }
                    let decoded = UIImage(cgImage: pixels)
                    Self.images.setObject(decoded, forKey: key, cost: pixels.bytesPerRow * pixels.height)
                    image = decoded
                } catch { }
            }
        }
        .onDisappear { player?.pause(); player = nil }
    }
}

@MainActor
private struct SocialActivity: View {
    @Environment(\.dismiss) private var dismiss
    let api: SocialAPI
    let onUnread: (Int) -> Void
    let onOpen: (SocialPost) -> Void
    @State private var items: [SocialNotice] = []
    @State private var cursor: String?
    @State private var through: Int64 = 0
    @State private var busy = false
    @State private var failed = false
    var body: some View {
        NavigationStack {
            List {
                if busy { ProgressView() }
                if failed { Button(AureaText.t("social_refresh")) { run { try await load() } } }
                if !busy && !failed && items.isEmpty { Text(AureaText.t("social_activity_empty")).foregroundStyle(AureaColors.lightTextMuted) }
                ForEach(items) { entry in
                    Button { run { onOpen(try await api.call("/posts/\(entry.post)", as: SocialPost.self)) } } label: {
                        HStack(spacing: 12) {
                            Circle().fill(entry.unread ? AureaColors.lightAccentInk : Color.clear).frame(width: 9, height: 9)
                                .accessibilityHidden(true)
                            VStack(alignment: .leading, spacing: 4) {
                                Text(entry.title).foregroundStyle(AureaColors.lightText)
                                Text(Date(timeIntervalSince1970: entry.createdAt / 1000), style: .relative)
                                    .font(.caption).foregroundStyle(AureaColors.lightTextMuted)
                            }
                            Spacer()
                            AureaSymbol(systemName: "chevron.right").mirrorsInRtl().font(.caption).accessibilityHidden(true)
                        }
                    }.disabled(busy)
                }
                if cursor != nil { Button(AureaText.t("social_more")) { run { try await load(more: true) } }.disabled(busy) }
            }.navigationTitle(AureaText.t("social_activity")).navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("editor_fechar")) { dismiss() } }
                ToolbarItem(placement: .primaryAction) {
                    if items.contains(where: \.unread) {
                        Button(AureaText.t("social_activity_mark_read")) { run {
                            _ = try await api.call("/notifications/read", method: "PUT", body: ["through": through], as: SocialDone.self)
                            try await load()
                        } }.disabled(busy)
                    }
                }
            }
            .refreshable { try? await load() }
        }.tint(AureaColors.lightAccentInk).task { run { try await load() } }
    }
    private func run(_ action: @escaping () async throws -> Void) {
        guard !busy else { return }
        busy = true; failed = false
        Task {
            defer { busy = false }
            do { try await action() } catch { if !Task.isCancelled { failed = true } }
        }
    }
    private func load(more: Bool = false) async throws {
        let suffix = more ? cursor.map { "?cursor=\(SocialAPI.query($0))" } ?? "" : ""
        let page = try await api.call("/notifications\(suffix)", as: SocialActivityResponse.self)
        let displayed = more ? Set(items.map(\.id)) : []
        items = (more ? items : []) + (page.items ?? []).filter { !displayed.contains($0.id) }
        cursor = page.cursor
        if !more { through = page.through ?? 0 }
        onUnread(page.unread)
    }
}

@MainActor
struct CommunityView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var conta: ContaModel
    @Environment(\.scenePhase) private var scenePhase
    let profileMode: Bool
    var onSignIn: (() -> Void)? = nil
    /// 20/12/2026: o Mural abre pelas opções do feed; Modelos pede um perfil aberto aqui.
    var onMural: (() -> Void)? = nil
    var openProfile: String? = nil
    var onOpenProfileConsumed: () -> Void = {}
    @StateObject private var state = SocialState()
    @State private var search = ""
    @State private var results: [SocialProfile] = []
    @State private var editing = false
    @State private var composing = false
    @State private var legacy = false
    @State private var storeOpen = false
    @State private var storeSoon = false
    /// Ligada pelo servidor (GET /store/config): sem armazenamento, "Em breve".
    @State private var storeReady = false
    @State private var verifying = false
    @State private var deleting: SocialPost?
    @State private var reporting: SocialPost?
    @State private var comments: SocialPost?
    @State private var activityOpen = false
    @State private var feedTools = false
    @State private var savingMediaID: String?
    @State private var pendingPost: SocialPost?
    @State private var people: String?
    @State private var grid = true
    /// Ação do menu de um post aberto na folha: roda quando a folha termina de fechar.
    @State private var afterComments: (() -> Void)?
    var body: some View {
        VStack(spacing: 0) {
            communityHeader
            Divider()
            if state.busy && !state.feed.isEmpty { ProgressView().frame(maxWidth: .infinity).padding(4) }
            if let error = state.error, !state.offline {
                VStack(alignment: .leading, spacing: 4) {
                    Text(error).font(.subheadline).foregroundStyle(AureaColors.lightDanger).accessibilityIdentifier("social.error")
                    if state.feed.isEmpty {
                        Button(AureaText.t("social_refresh")) { state.run { try await state.refresh() } }
                            .frame(minHeight: 44).disabled(state.busy)
                    }
                }.frame(maxWidth: .infinity, alignment: .leading).padding(.horizontal, 20).padding(.vertical, 8)
            }
            if state.offline && state.feed.isEmpty && !state.busy {
                ScrollView {
                    VStack(spacing: 15) {
                        CupertinoGlyph.text(CupertinoGlyph.ExclamationmarkTriangle, size: 48, color: AureaColors.lightTextMuted)
                        Text(AureaText.t("conta_erro_rede")).font(.aurea(size: 12, weight: .bold)).foregroundStyle(AureaColors.lightText)
                            .multilineTextAlignment(.center).frame(maxWidth: 300)
                    }.frame(maxWidth: .infinity).padding(.top, 120).padding(24)
                    .background(ScrollBounceProbe(bounces: true).accessibilityHidden(true))
                }
                .refreshable { await state.pullRefresh() }
                .accessibilityIdentifier("home.feed.offline")
            } else if state.busy && state.feed.isEmpty && state.me == nil {
                Spacer()
                ProgressView().tint(AureaColors.lightAccentInk).accessibilityIdentifier("home.feed.loading")
                Spacer()
            } else {
            ScrollViewReader { scroll in
            ScrollView {
                LazyVStack(spacing: 6) {
                    if let profile = state.profile { profileTop(profile) }
                    else if feedTools { feedHeader.padding(.horizontal, 14).id("social.feed.options.top") }
                    if state.feed.isEmpty {
                        if state.busy {
                            ProgressView().tint(AureaColors.lightAccentInk).padding(.vertical, 24)
                                .accessibilityIdentifier("home.feed.loading")
                        } else if state.error == nil {
                            Text(emptyFeedText).multilineTextAlignment(.center)
                                .foregroundStyle(AureaColors.lightTextMuted).padding(24)
                        }
                    }
                    feedPosts
                    if let cursor = state.cursor {
                        Button(AureaText.t("social_more")) { state.run { try await state.loadFeed(more: true) } }
                            .frame(minHeight: 44).disabled(state.busy)
                            .task(id: cursor) {
                                if state.activityAvailable && state.error == nil { state.run { try await state.loadFeed(more: true) } }
                            }
                    }
                }.frame(maxWidth: 620).padding(.top, state.profile == nil ? 8 : 0).padding(.bottom, 69)
                .frame(maxWidth: .infinity)
                .background(ScrollBounceProbe(bounces: true).accessibilityHidden(true))
            }
            .refreshable { await state.pullRefresh() }
            .accessibilityIdentifier("social.feed")
            .onChange(of: feedTools) { open in
                if open { scroll.scrollTo("social.feed.options.top", anchor: .top) }
            }
            }
            }
        }.background(AureaColors.lightBackground).foregroundStyle(AureaColors.lightText).tint(AureaColors.lightAccentInk)
            .accessibilityIdentifier("social.screen")
            .task(id: [profileMode ? "profile" : "feed", conta.sessao()?.token ?? ""]) {
                await state.start(conta.sessao(), own: profileMode)
                // Modelos: tocar no autor de um modelo abre o perfil dele aqui, depois da primeira carga.
                if let id = openProfile, state.me != nil, !Task.isCancelled {
                    onOpenProfileConsumed()
                    state.run { try await state.open(id) }
                }
            }
            .task(id: state.activityAvailable && !activityOpen && scenePhase == .active) {
                if state.activityAvailable && !activityOpen && scenePhase == .active { await state.pollActivity() }
            }
            .task { storeReady = await StoreAPI.ready(token: conta.sessao()?.token ?? "") }
            .task(id: search) {
                if search.trimmingCharacters(in: .whitespaces).count < 2 { results = []; return }
                do {
                    try await Task.sleep(nanoseconds: 300_000_000)
                    let r = try await state.api.call("/profiles?q=\(SocialAPI.query(search.replacingOccurrences(of: "@", with: "")))", as: SocialPage<SocialProfile>.self)
                    try Task.checkCancellation(); results = r.items
                } catch { if !Task.isCancelled { state.fail(error) } }
            }
            .sheet(isPresented: $editing) {
                if let me = state.me { SocialEditProfile(profile: me, api: state.api, profileMedia: state.profileMedia) { p in state.me = p; if profileMode || state.profile?.id == p.id { state.profile = p }; editing = false } }
            }
            .sheet(isPresented: $composing) {
                SocialCompose(api: state.api, feedFilters: state.feedFilters, canAnnounce: state.canVerify, mediaPosts: state.mediaPosts,
                              initialCategory: officialFeed ? .announcement : (
                                state.profile == nil && state.feedCategory == .showcase ? .showcase : .all)) {
                    composing = false; state.run { try await state.refresh() }
                }.environmentObject(model)
            }
            .sheet(isPresented: $activityOpen, onDismiss: {
                comments = pendingPost; pendingPost = nil
            }) {
                SocialActivity(api: state.api, onUnread: { state.unread = $0 }, onOpen: { post in
                    pendingPost = post; activityOpen = false
                })
            }
            .sheet(item: $comments, onDismiss: { let action = afterComments; afterComments = nil; action?() }) { post in
                SocialComments(post: post, own: state.me, replies: state.activityAvailable, api: state.api,
                    openProfile: { id in comments = nil; state.run { try await state.open(id) } },
                    onCommentDelta: { state.updateComments(post.id, delta: $0) },
                    onDownload: { asset in afterComments = { download(asset) }; comments = nil },
                    menu: AnyView(postMenu(post, inSheet: true)))
                    .presentationDetents([.large])
            }
            .sheet(isPresented: $legacy) { HomeCommunityPresets().padding(.top, 24) }
            .fullScreenCover(isPresented: $storeOpen) { StoreView().environmentObject(model).environmentObject(conta) }
            .alert(AureaText.t("store_soon"), isPresented: $storeSoon) {
                Button(AureaText.t("editor_fechar"), role: .cancel) {}
            } message: { Text(AureaText.t("store_soon_message")) }
            .sheet(isPresented: Binding(get: { people != nil }, set: { if !$0 { people = nil } })) {
                if let type = people, let p = state.profile { SocialPeople(profileID: p.id, type: type, api: state.api) { id in people = nil; state.run { try await state.open(id) } } }
            }
            .confirmationDialog(AureaText.t("social_verification"), isPresented: $verifying, titleVisibility: .visible) {
                ForEach(socialBadges, id: \.0) { badge in Button(AureaText.t(badge.1)) { guard let id = state.profile?.id else { return }; state.run {
                    state.profile = try await state.api.call("/profiles/\(id)/verification", method: "PUT", body: ["verification": badge.0], as: SocialAccount.self).profile
                    try await state.loadFeed()
                } } }
            }
            .alert(AureaText.t("social_delete_post"), isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } })) {
                Button(AureaText.t("social_delete"), role: .destructive) { guard let post = deleting else { return }; deleting = nil; state.run {
                    _ = try await state.api.call("/posts/\(post.id)", method: "DELETE", as: SocialDone.self)
                    state.highlights.removeAll { $0.id == post.id }; try await state.loadFeed()
                } }
                Button(AureaText.t("editor_fechar"), role: .cancel) { deleting = nil }
            }
            .confirmationDialog(AureaText.t("mod_report_title"),
                isPresented: Binding(get: { reporting != nil }, set: { if !$0 { reporting = nil } }),
                titleVisibility: .visible, presenting: reporting) { post in
                ForEach(socialReportReasons, id: \.0) { reason in
                    Button(AureaText.t(reason.1)) { state.run {
                        _ = try await state.api.call("/reports", method: "POST", body: ["kind": "post", "id": post.id, "reason": reason.0], as: SocialDone.self)
                        model.toast = AureaText.t("mod_report_thanks")
                    } }
                }
            }
    }
    private var officialFeed: Bool { state.profile == nil && state.feedTab == .official }

    private var communityHeader: some View {
        HStack(spacing: 0) {
            if state.profile != nil && (!profileMode || state.profile?.id != state.me?.id) {
                Button { state.run { try await state.leaveProfile() } } label: {
                    headerIcon("chevron.left").mirrorsInRtl()
                }.accessibilityLabel(AureaText.t("common_back")).disabled(state.busy)
            }
            Text(AureaText.t(officialFeed ? "social_official_tab" : state.profile == nil ? "social_community" : "social_profile"))
                .font(.aurea(size: 21, weight: .bold)).foregroundStyle(AureaColors.lightText)
                .lineLimit(1).minimumScaleFactor(0.8)
            Spacer(minLength: 4)
            if state.profile == nil {
                Button {
                    feedTools.toggle()
                    if !feedTools { search = "" }
                } label: {
                    headerIcon("slider.horizontal.3")
                        .foregroundStyle(feedTools ? AureaColors.lightAccentInk : AureaColors.lightText)
                }.accessibilityLabel(AureaText.t("social_feed_options"))
                    .accessibilityAddTraits(feedTools ? .isSelected : [])
                    .accessibilityIdentifier("social.feed.options")
                if !officialFeed || state.canVerify {
                    Button { if state.me?.username.isEmpty != false { editing = true } else { composing = true } } label: {
                        headerIcon("plus.square")
                    }.accessibilityLabel(AureaText.t(officialFeed ? "social_create_announcement" : "social_create_post"))
                        .accessibilityIdentifier("social.compose").disabled(state.me == nil || state.busy)
                }
            }
            if state.activityAvailable {
                Button { activityOpen = true } label: {
                    headerIcon("bubble").overlay(alignment: .topTrailing) {
                        if state.unread > 0 {
                            Text(state.unread > 99 ? "99+" : "\(state.unread)").font(.caption2.bold())
                                .padding(.horizontal, 5).padding(.vertical, 3)
                                .foregroundStyle(AureaColors.onAccent).background(AureaColors.accent, in: Capsule())
                        }
                    }
                }.accessibilityLabel(AureaText.t("social_activity_unread", state.unread)).accessibilityIdentifier("social.activity")
            }
            if state.profile == nil, let me = state.me {
                Button {
                    feedTools = false; search = ""
                    state.run { try await state.open(me.id) }
                } label: {
                    SocialAvatar(profile: me, size: 32).frame(width: 44, height: 44).contentShape(Rectangle())
                }.accessibilityLabel(AureaText.t("social_my_profile")).accessibilityIdentifier("social.myProfile").disabled(state.busy)
            } else if state.profile == nil, !conta.logado, let onSignIn {
                Button(action: onSignIn) { headerIcon("person.crop.circle") }
                    .accessibilityLabel(AureaText.t("conta_entrar")).accessibilityIdentifier("social.signIn")
            }
        }.buttonStyle(.plain)
            .padding(.leading, 16).padding(.trailing, 8).frame(minHeight: 56)
    }

    private func headerIcon(_ name: String) -> some View {
        AureaSymbol(systemName: name).font(.system(size: 21, weight: AureaIconWeight.symbol))
            .frame(width: 44, height: 44).contentShape(Rectangle())
    }

    private var feedHeader: some View {
        VStack(alignment: .leading, spacing: 12) {
            TextField(AureaText.t("social_search"), text: $search).textInputAutocapitalization(.never).autocorrectionDisabled()
                .textFieldStyle(.roundedBorder).accessibilityIdentifier("social.search")
            ForEach(results) { p in Button { feedTools = false; search = ""; state.run { try await state.open(p.id) } } label: { SocialAuthor(profile: p) }.buttonStyle(.plain).disabled(state.busy) }
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 8) {
                    ForEach(SocialFeedTab.allCases.filter { state.feedFilters || $0 != .official }, id: \.self) { tab in
                        Button {
                            guard state.feedTab != tab else { return }
                            state.run { state.feedTab = tab; try await state.resetFeed() }
                        } label: {
                            Text(tab.title).fontWeight(state.feedTab == tab ? .bold : .regular).frame(minHeight: 36)
                        }.buttonStyle(.bordered)
                            .accessibilityAddTraits(state.feedTab == tab ? .isSelected : [])
                            .accessibilityIdentifier("social.tab.\(tab)")
                    }
                }
            }.disabled(state.busy)
            if state.feedFilters {
                ScrollView(.horizontal, showsIndicators: false) {
                    HStack(spacing: 16) {
                        SocialChoice(label: AureaText.t("social_sort"), options: SocialFeedSort.allCases, title: { $0.title },
                                     selection: Binding(get: { state.feedSort }, set: { value in
                            guard state.feedSort != value else { return }
                            state.run { state.feedSort = value; try await state.resetFeed() }
                        })).accessibilityIdentifier("social.sort")
                        if !officialFeed {
                            SocialChoice(label: AureaText.t("social_filter"), options: SocialCategory.allCases.filter { $0 != .announcement },
                                         title: { $0.title }, selection: Binding(get: { state.feedCategory }, set: { value in
                                guard state.feedCategory != value else { return }
                                state.run { state.feedCategory = value; try await state.resetFeed() }
                            })).accessibilityIdentifier("social.category")
                        }
                    }
                }.disabled(state.busy)
            }
            // 0.4.6: a Loja da Comunidade (plugins, efeitos e presets). Par do Android.
            // Enquanto o armazenamento (R2) não está ativo no servidor: "Em breve".
            // Beta (nov/2026): na linha dos filtros o nome quebrava no meio; agora tem a linha dele.
            if !officialFeed {
                Button(AureaText.t("store_title") + (storeReady ? "" : " · " + AureaText.t("store_soon"))) {
                    if storeReady { storeOpen = true } else { storeSoon = true }
                }.lineLimit(1).truncationMode(.tail).frame(minHeight: 44).accessibilityIdentifier("social.store").disabled(state.busy)
                Button(AureaText.t("pn_caption")) { legacy = true }.lineLimit(1).frame(minHeight: 44)
                if let onMural {
                    Button(AureaText.t("mural_title"), action: onMural).lineLimit(1).frame(minHeight: 44)
                        .accessibilityIdentifier("social.mural")
                }
            }
        }
    }
    private func profileHeader(_ p: SocialProfile) -> some View {
        SocialProfileHeader(profile: p, api: state.api, own: p.id == state.me?.id, busy: state.busy, canVerify: state.canVerify,
            animateBanner: !editing && !composing && !activityOpen && !storeOpen && comments == nil && people == nil,
            onPeople: { people = $0 }, onEdit: { editing = true },
            onCompose: { if state.me?.username.isEmpty != false { editing = true } else { composing = true } },
            onFollow: { state.run { try await state.follow(p) } },
            onBlock: { state.run { try await state.block(p) } },
            onReport: { reason in state.run {
                _ = try await state.api.call("/reports", method: "POST", body: ["kind": "user", "id": p.id, "reason": reason], as: SocialDone.self)
                model.toast = AureaText.t("mod_report_thanks")
            } },
            onVerify: { verifying = true })
    }

    /// Cabeçalho, destaques e o título das publicações.
    @ViewBuilder private func profileTop(_ p: SocialProfile) -> some View {
        profileHeader(p)
        if !state.highlights.isEmpty || (state.profileMedia && p.id == state.me?.id && !state.feed.isEmpty) {
            SocialHighlights(posts: state.highlights, api: state.api) { comments = $0 }
        }
        if !state.feed.isEmpty { SocialPostsTitle(grid: $grid) }
    }

    @ViewBuilder private var feedPosts: some View {
        if state.profile != nil && grid {
            ForEach(SocialPostRow.rows(state.feed)) { row in gridRow(row) }
        } else {
            ForEach(state.feed) { post in postCard(post) }
        }
    }

    private func gridRow(_ row: SocialPostRow) -> some View {
        HStack(alignment: .top, spacing: AureaDims.s1) {
            ForEach(row.posts) { post in
                SocialPostTile(post: post, api: state.api) { comments = post }
                    .clipShape(RoundedRectangle(cornerRadius: AureaDims.radiusSm))
                    .frame(maxWidth: .infinity)
                    .overlay(alignment: .topTrailing) {
                        if state.me?.id == post.author.id || state.canVerify { postMenu(post, overlay: true) }
                    }
            }
            ForEach(0..<max(0, socialProfileColumns - row.posts.count), id: \.self) { _ in
                Color.clear.frame(maxWidth: .infinity, maxHeight: 1)
            }
        }.padding(.horizontal, AureaDims.s1)
    }

    private var emptyFeedText: String {
        if officialFeed { return AureaText.t("social_empty_announcements") }
        if let id = state.profile?.id, id == state.me?.id { return AureaText.t("profile_empty_own") }
        return AureaText.t("social_empty")
    }

    private func toggleHighlight(_ post: SocialPost) {
        state.run {
            do {
                let added = try await state.highlight(post)
                model.toast = AureaText.t(added ? "profile_highlight_added" : "profile_highlight_removed")
            } catch let failure as SocialFailure where failure.code == "highlight_limit" {
                model.toast = AureaText.t("profile_highlight_limit")
            }
        }
    }

    /// Menu "⋯" do post: no cartão, sobre a miniatura da grade (`overlay`) e na folha do post
    /// (`inSheet`: a folha fecha antes, porque o alerta é da tela de baixo).
    private func postMenu(_ post: SocialPost, overlay: Bool = false, inSheet: Bool = false) -> some View {
        let act: (@escaping () -> Void) -> Void = { action in
            if inSheet { afterComments = action; comments = nil } else { action() }
        }
        let own = state.me?.id == post.author.id
        return Menu {
            if state.profileMedia && own {
                Button { act { toggleHighlight(post) } } label: {
                    Label(AureaText.t(post.highlighted == true ? "profile_highlight_remove" : "profile_highlight_add"),
                          systemImage: post.highlighted == true ? "star.fill" : "star")
                }
            }
            if post.media != nil, !inSheet, let asset = post.asset {
                Button { download(asset) } label: { Label(asset.name, systemImage: "arrow.down.to.line") }
            }
            if !own {
                Button { act { reporting = post } } label: { Label(AureaText.t("mod_report"), systemImage: "flag") }
            }
            if own || state.canVerify {
                Button(role: .destructive) { act { deleting = post } } label: { Label(AureaText.t("social_delete_post"), systemImage: "trash") }
            }
        } label: {
            if overlay {
                AureaSymbol(systemName: "ellipsis").font(.system(size: AureaDims.iconXs, weight: .bold)).foregroundStyle(.white)
                    .frame(width: 28, height: 28).background(.black.opacity(0.55), in: Circle())
                    .frame(width: AureaDims.minTap, height: AureaDims.minTap).contentShape(Rectangle())
            } else {
                headerIcon("ellipsis").foregroundStyle(AureaColors.lightTextMuted)
            }
        }.buttonStyle(.plain).disabled(state.busy).accessibilityLabel(AureaText.t("mod_more_actions"))
            .accessibilityIdentifier("social.more.\(post.id)")
    }
    private func postCard(_ post: SocialPost) -> some View {
        VStack(alignment: .leading, spacing: 0) {
            postAuthor(post)
            postArtwork(post)
            postActions(post)
            if post.media != nil && !post.body.isEmpty {
                Button { comments = post } label: {
                    Text(post.body).lineLimit(3).frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 14)
                }.buttonStyle(.plain).accessibilityHint(AureaText.t("social_open_post"))
            }
            HStack(spacing: 8) {
                if let category = post.category.flatMap(SocialCategory.init(rawValue:)), category != .text && category != .all {
                    Text(category.title).foregroundStyle(AureaColors.lightAccentInk)
                }
                Text(Date(timeIntervalSince1970: post.createdAt / 1000), style: .relative)
                    .foregroundStyle(AureaColors.lightTextMuted)
            }.font(.caption).padding(.horizontal, 14).padding(.top, 2).padding(.bottom, 10)
            Divider()
        }.frame(maxWidth: .infinity, alignment: .leading)
            .background(AureaColors.lightSurface)
    }

    private func postAuthor(_ post: SocialPost) -> some View {
        HStack(spacing: 0) {
            Button {
                feedTools = false; search = ""
                state.run { try await state.open(post.author.id) }
            } label: {
                SocialAuthor(profile: post.author, compact: true)
            }.buttonStyle(.plain).disabled(state.busy)
            postMenu(post)
        }.padding(.leading, 14).padding(.trailing, 4).accessibilityIdentifier("social.author.\(post.id)")
    }

    private func postArtwork(_ post: SocialPost) -> some View {
        let file = post.media ?? post.asset
        let badge = AureaColors.lightBackground.opacity(0.94)
        return Group {
            if let media = post.media {
                SocialPostMedia(asset: media, api: state.api, onOpen: { comments = post })
            } else {
                Button { comments = post } label: {
                    VStack(alignment: .leading, spacing: 8) {
                        if !post.body.isEmpty { Text(post.body).lineLimit(6) }
                        if let asset = post.asset {
                            Label(asset.name, systemImage: asset.kind == "project" ? "square.stack" : "sparkles")
                                .font(.caption).lineLimit(1).foregroundStyle(AureaColors.lightAccentInk)
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(.top, 10).padding(.leading, 14).padding(.bottom, 14).padding(.trailing, file == nil ? 14 : 65)
                    .frame(minHeight: file == nil ? 48 : 64, alignment: .top)
                    .contentShape(Rectangle())
                }.buttonStyle(.plain).accessibilityHint(AureaText.t("social_open_post"))
            }
        }.overlay(alignment: .bottomTrailing) {
            if let file {
                Button { download(file) } label: {
                    headerIcon("arrow.down.to.line").background(badge, in: Circle())
                }.buttonStyle(.plain).padding(8).accessibilityLabel(AureaText.t("social_download"))
                    .accessibilityIdentifier("social.download.\(post.id)")
                    .disabled(state.busy || (file.isMedia && savingMediaID != nil))
            }
        }.accessibilityIdentifier("social.post.\(post.id)")
    }

    private func postActions(_ post: SocialPost) -> some View {
        HStack(spacing: 0) {
            Button { state.run { try await state.like(post) } } label: {
                postActionLabel(post.liked ? "heart.fill" : "heart", count: post.likes,
                                tint: post.liked ? AureaColors.lightAccentInk : AureaColors.lightText)
            }.disabled(state.busy)
                .accessibilityLabel("\(post.likes) \(AureaText.t("social_likes"))").accessibilityIdentifier("social.like.\(post.id)")
            Button { comments = post } label: { postActionLabel("bubble", count: post.comments) }
                .accessibilityLabel("\(post.comments) \(AureaText.t("social_comments"))").accessibilityIdentifier("social.comments.\(post.id)")
            ShareLink(item: SocialAPI.shareText(post)) { postActionLabel("square.and.arrow.up") }
                .accessibilityLabel(AureaText.t("editor_compartilhar")).accessibilityIdentifier("social.share.\(post.id)")
            Spacer(minLength: 0)
        }.buttonStyle(.plain).padding(.horizontal, 4).frame(minHeight: 48)
    }

    private func postActionLabel(_ symbol: String, count: Int = 0, tint: Color = AureaColors.lightText) -> some View {
        HStack(spacing: 5) {
            AureaSymbol(systemName: symbol).font(.system(size: 21, weight: AureaIconWeight.symbol)).foregroundStyle(tint)
            if count > 0 { Text("\(count)").font(.subheadline) }
        }.padding(.horizontal, 9).frame(minWidth: 44, minHeight: 48).contentShape(Rectangle())
    }

    private func saveMedia(_ asset: SocialAsset) {
        guard savingMediaID == nil else { return }
        savingMediaID = asset.id
        Task {
            defer { savingMediaID = nil }
            do {
                let permission = await PHPhotoLibrary.requestAuthorization(for: .addOnly)
                guard permission == .authorized || permission == .limited else { throw SocialFailure(code: "gallery_denied") }
                let file = try await state.api.download(asset)
                defer { try? FileManager.default.removeItem(at: file) }
                try await PHPhotoLibrary.shared().performChanges {
                    let request = PHAssetCreationRequest.forAsset()
                    request.addResource(with: asset.kind == "video" ? .video : .photo, fileURL: file, options: nil)
                }
                model.toast = AureaText.t("social_media_saved_gallery")
            } catch {
                model.toast = AureaText.t("social_media_save_failed")
            }
        }
    }
    private func download(_ asset: SocialAsset) {
        if asset.isMedia { saveMedia(asset); return }
        // 20/12/2026: a mesma importação do "Usar" de Modelos.
        state.run { try await importSocialAsset(model: model, api: state.api, asset: asset) }
    }
}

/// Baixa o anexo de um post (projeto ou preset) e o põe no app: o projeto entra na lista pelo
/// importador do "Importar arquivo do projeto" (totalmente editável) e o preset vai para a
/// biblioteca. Usado pelo download da Comunidade e pelo "Usar" de Modelos (par do
/// CommunityImport.kt). `onProject` recebe o projeto que entrou.
@MainActor
func importSocialAsset(model: AureaModel, api: SocialAPI, asset: SocialAsset,
                       onProject: ((ProjectFile) -> Void)? = nil) async throws {
    if asset.isMedia { throw SocialFailure(code: "invalid_file") }
    let file = try await api.download(asset)
    if asset.kind == "project" {
        model.importProjectFile(file, onImported: onProject) { try? FileManager.default.removeItem(at: file) }
        return
    }
    defer { try? FileManager.default.removeItem(at: file) }
    let data = try Data(contentsOf: file)
    guard let value = try JSONSerialization.jsonObject(with: data) as? [String: Any], value["aurea_preset"] as? Int == 1,
          let raw = value["kind"] as? String,
          let kind = ["effects": PanelPresetKind.effects, "text": .text, "animation": .animation, "caption": .caption, "curve": .curve][raw] else { throw SocialFailure(code: "invalid_preset") }
    try FileManager.default.createDirectory(at: kind.directory, withIntermediateDirectories: true)
    let name = (value["name"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? (asset.name as NSString).deletingPathExtension
    var target = kind.directory.appendingPathComponent(PanelPresetKind.fileName(name)), index = 2
    while FileManager.default.fileExists(atPath: target.path) { target = kind.directory.appendingPathComponent(PanelPresetKind.fileName("\(name) (\(index))")); index += 1 }
    try data.write(to: target, options: .atomic); model.toast = AureaText.t("social_saved")
}

func copySocialMedia(_ source: URL, maxBytes: Int, extension suffix: String) throws -> URL {
    let size = try source.resourceValues(forKeys: [.fileSizeKey]).fileSize ?? 0
    guard (1...maxBytes).contains(size) else { throw SocialFailure(code: "file_too_large") }
    let destination = FileManager.default.temporaryDirectory.appendingPathComponent("aurea-media-\(UUID().uuidString).\(suffix)")
    try FileManager.default.copyItem(at: source, to: destination)
    return destination
}

private struct SocialMovieFile: Transferable {
    let url: URL
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .movie) { SentTransferredFile($0.url) } importing: { received in
            let ext = received.file.pathExtension.lowercased()
            let url = try copySocialMedia(received.file, maxBytes: 90 * 1024 * 1024, extension: ext == "mov" ? "mov" : "mp4")
            return SocialMovieFile(url: url)
        }
    }
}

struct SocialImageFile: Transferable {
    let url: URL
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .image) { SentTransferredFile($0.url) } importing: { received in
            guard let source = CGImageSourceCreateWithURL(received.file as CFURL, nil),
                  let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                    kCGImageSourceCreateThumbnailFromImageAlways: true,
                    kCGImageSourceCreateThumbnailWithTransform: true,
                    kCGImageSourceThumbnailMaxPixelSize: 1920,
                  ] as CFDictionary) else { throw SocialFailure(code: "invalid_image") }
            let url = FileManager.default.temporaryDirectory.appendingPathComponent("aurea-photo-\(UUID().uuidString).jpg")
            guard let output = CGImageDestinationCreateWithURL(url as CFURL, UTType.jpeg.identifier as CFString, 1, nil)
            else { throw SocialFailure(code: "invalid_image") }
            CGImageDestinationAddImage(output, image, [kCGImageDestinationLossyCompressionQuality: 0.87] as CFDictionary)
            guard CGImageDestinationFinalize(output) else {
                try? FileManager.default.removeItem(at: url)
                throw SocialFailure(code: "invalid_image")
            }
            return SocialImageFile(url: url)
        }
    }
}

@MainActor
private struct SocialCompose: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    let api: SocialAPI
    let feedFilters: Bool
    let canAnnounce: Bool
    let mediaPosts: Bool
    /// "Publicar modelo" (20/12/2026): abre já na lista de projetos ("project") ou de presets ("preset").
    var initialPicker: String? = nil
    var titleKey = "social_create_post"
    let posted: () -> Void
    @State private var bodyText = ""
    /// O arquivo (projeto ou preset) e, à parte, a foto ou o vídeo: o servidor aceita os dois no
    /// mesmo post (20/12/2026), o vídeo vira a prévia do modelo e o projeto continua baixável.
    @State private var attachment: URL?
    @State private var kind = "preset"
    @State private var media: URL?
    @State private var mediaKind = "image"
    @State private var picker: String?
    @State private var pickedMedia: PhotosPickerItem?
    @State private var presets: [PanelPresetEntry] = []
    @State private var projects: [HomeProjectEntry] = []
    @State private var temporary: [URL] = []
    @State private var busy = false
    @State private var error: String?
    @State private var category: SocialCategory

    init(api: SocialAPI, feedFilters: Bool, canAnnounce: Bool, mediaPosts: Bool, initialCategory: SocialCategory,
         initialPicker: String? = nil, titleKey: String = "social_create_post", posted: @escaping () -> Void) {
        self.api = api
        self.feedFilters = feedFilters
        self.canAnnounce = canAnnounce
        self.mediaPosts = mediaPosts
        self.initialPicker = initialPicker
        self.titleKey = titleKey
        self.posted = posted
        _category = State(initialValue: initialCategory)
    }

    var body: some View {
        NavigationStack {
            Form {
                if feedFilters {
                    Picker(AureaText.t("social_post_type"), selection: $category) {
                        Text(AureaText.t("social_standard_post")).tag(SocialCategory.all)
                        Text(SocialCategory.showcase.title).tag(SocialCategory.showcase)
                        if canAnnounce { Text(SocialCategory.announcement.title).tag(SocialCategory.announcement) }
                    }.disabled(busy).accessibilityIdentifier("social.post.category")
                }
                TextField(AureaText.t("social_post_hint"), text: $bodyText, axis: .vertical).lineLimit(3...8).accessibilityIdentifier("social.post.body")
                if mediaPosts {
                    PhotosPicker(selection: $pickedMedia, matching: .any(of: [.images, .videos]), preferredItemEncoding: .current) {
                        Label(AureaText.t("social_attach_media"), systemImage: "photo.on.rectangle")
                    }.disabled(busy).accessibilityIdentifier("social.attach.media")
                }
                HStack {
                    Button(AureaText.t("social_attach_preset")) { presets = PanelPresetEntry.loadAll().filter { $0.textPreset == nil }; picker = "preset" }.buttonStyle(.borderless)
                    Spacer()
                    Button(AureaText.t("social_attach_project")) { projects = scanHomeProjects(); picker = "project" }.buttonStyle(.borderless)
                }.disabled(busy)
                if let media { HStack { Text(media.lastPathComponent); Spacer(); Button(AureaText.t("social_remove")) { self.media = nil }.disabled(busy) } }
                if let attachment { HStack { Text(attachment.lastPathComponent); Spacer(); Button(AureaText.t("social_remove")) { self.attachment = nil }.disabled(busy) } }
                // Um projeto ou preset sem prévia aparece em Modelos só com o ícone: a dica sugere a prévia.
                if mediaPosts && attachment != nil && media == nil {
                    Text(AureaText.t("models_preview_hint")).font(.caption).foregroundStyle(AureaColors.lightAccentInk)
                        .accessibilityIdentifier("social.preview.hint")
                }
                if media != nil {
                    Text(AureaText.t("social_media_limits")).font(.caption).foregroundStyle(AureaColors.lightTextMuted)
                }
                if media == nil || attachment != nil {
                    Text(AureaText.t("social_file_limit")).font(.caption).foregroundStyle(AureaColors.lightTextMuted)
                }
                if let error { Text(error).foregroundStyle(AureaColors.lightDanger) }
                Button { publish() } label: { if busy { ProgressView() } else { Text(AureaText.t("social_publish")) } }
                    .disabled(busy || bodyText.count > 2000 || (bodyText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty && attachment == nil && media == nil)).accessibilityIdentifier("social.publish")
            }.navigationTitle(AureaText.t(titleKey)).navigationBarTitleDisplayMode(.inline)
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("editor_fechar")) { dismiss() }.disabled(busy) } }
                .sheet(isPresented: Binding(get: { picker != nil }, set: { if !$0 { picker = nil } })) {
                    NavigationStack { List {
                        if picker == "preset" {
                            if presets.isEmpty { Text(AureaText.t("social_no_files")) }
                            ForEach(presets) { p in Button(p.name) {
                                do {
                                    guard let source = p.source else { throw SocialFailure(code: "invalid_file") }
                                    let dir = FileManager.default.temporaryDirectory.appendingPathComponent("community-\(UUID().uuidString)")
                                    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
                                    let file = dir.appendingPathComponent(PanelPresetKind.fileName(p.name))
                                    try source.write(to: file, atomically: true, encoding: .utf8); temporary.append(dir); attachment = file; kind = "preset"; picker = nil
                                } catch { self.error = AureaText.t("social_error"); picker = nil }
                            } }
                        } else {
                            if projects.isEmpty { Text(AureaText.t("social_no_files")) }
                            ForEach(projects) { p in Button(p.title) {
                                picker = nil; busy = true
                                model.exportProjectFile(path: p.file.url.path, title: p.title, includeMedia: true, requireComplete: true) { url in
                                    busy = false
                                    guard let url else { error = model.toast ?? AureaText.t("social_error"); return }
                                    attachment = url; temporary.append(url); kind = "project"
                                }
                            } }
                        }
                    }.navigationTitle(AureaText.t(picker == "preset" ? "social_attach_preset" : "social_attach_project")).toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button(AureaText.t("editor_fechar")) { picker = nil }
                        }
                    }
                    }
                }
        }.tint(AureaColors.lightAccentInk).interactiveDismissDisabled(busy)
            .task(id: pickedMedia) {
                guard let item = pickedMedia else { return }
                busy = true; error = nil
                defer { busy = false }
                do {
                    let video = item.supportedContentTypes.contains { $0.conforms(to: .movie) }
                    let url: URL?
                    if video { url = try await item.loadTransferable(type: SocialMovieFile.self)?.url }
                    else { url = try await item.loadTransferable(type: SocialImageFile.self)?.url }
                    guard let url else { throw SocialFailure(code: "invalid_file") }
                    if Task.isCancelled { try? FileManager.default.removeItem(at: url); return }
                    temporary.append(url); media = url; mediaKind = video ? "video" : "image"
                } catch {
                    if !Task.isCancelled {
                        self.error = AureaText.t((error as? SocialFailure)?.code == "file_too_large" ? "social_media_limits" : "social_media_error")
                    }
                }
            }
            .onDisappear { if !busy { for file in temporary { try? FileManager.default.removeItem(at: file) } } }
            .task {
                // "Publicar modelo": a lista do tipo escolhido abre por cima, depois de a folha subir.
                guard let initialPicker else { return }
                try? await Task.sleep(nanoseconds: 400_000_000)
                guard !Task.isCancelled else { return }
                if initialPicker == "preset" { presets = PanelPresetEntry.loadAll().filter { $0.textPreset == nil } }
                else { projects = scanHomeProjects() }
                picker = initialPicker
            }
    }
    private func publish() {
        busy = true; error = nil
        Task { defer { busy = false }
            var mediaFailed = false
            do {
                var mediaID: String?
                if let media {
                    mediaFailed = true
                    mediaID = try await api.upload(media, kind: mediaKind).id
                    mediaFailed = false
                }
                do {
                    var asset: String?
                    if let attachment { asset = try await api.upload(attachment, kind: kind).id }
                    var post: [String: Any] = ["body": bodyText]
                    if let asset { post["asset"] = asset }
                    if let mediaID { post["media"] = mediaID }
                    if feedFilters && category != .all { post["category"] = category.rawValue }
                    _ = try await api.call("/posts", method: "POST", body: post, as: SocialDone.self)
                } catch {
                    if let mediaID { _ = try? await api.call("/media/\(mediaID)", method: "DELETE", as: SocialDone.self) }
                    throw error
                }
                for file in temporary { try? FileManager.default.removeItem(at: file) }; temporary = []; posted()
            } catch {
                let code = (error as? SocialFailure)?.code
                if code == "invalid_video" || code == "invalid_image" { self.error = AureaText.t("social_media_error") }
                else if code == "file_too_large" && mediaFailed { self.error = AureaText.t("social_media_limits") }
                else { self.error = (error as? SocialFailure)?.message ?? AureaText.t("social_error") }
            }
        }
    }
}

@MainActor
private struct SocialComments: View {
    @Environment(\.dismiss) private var dismiss
    @EnvironmentObject private var model: AureaModel
    let post: SocialPost; let own: SocialProfile?; let replies: Bool; let api: SocialAPI
    let openProfile: (String) -> Void
    let onCommentDelta: (Int) -> Void
    let onDownload: (SocialAsset) -> Void
    let menu: AnyView
    @State private var items: [SocialComment] = []
    @State private var cursor: String?
    @State private var text = ""
    @State private var busy = false
    @State private var error: String?
    @State private var replyTo: SocialComment?
    @State private var reporting: SocialComment?
    @State private var submittedComment: String?
    @FocusState private var commentFieldFocused: Bool
    var body: some View {
        NavigationStack {
            VStack {
                if busy { ProgressView() }
                if let error { Text(error).foregroundStyle(AureaColors.lightDanger); Button(AureaText.t("social_refresh")) { run { try await load() } } }
                ScrollViewReader { scroll in
                ScrollView { LazyVStack(alignment: .leading, spacing: 16) {
                    HStack(spacing: 0) {
                        Button { openProfile(post.author.id) } label: { SocialAuthor(profile: post.author) }.buttonStyle(.plain)
                        menu
                    }
                    if let media = post.media { SocialPostMedia(asset: media, api: api, detail: true) }
                    if !post.body.isEmpty { Text(post.body).textSelection(.enabled) }
                    // A grade do perfil só mostra a miniatura: baixar fica aqui.
                    if let asset = post.asset {
                        Button { onDownload(asset) } label: {
                            Label(asset.name, systemImage: "arrow.down.to.line").lineLimit(1).frame(maxWidth: .infinity, minHeight: 32)
                        }.buttonStyle(.bordered).disabled(busy)
                            .accessibilityLabel(AureaText.t("social_download") + ", " + asset.name)
                            .accessibilityIdentifier("social.detail.download")
                    }
                    Divider()
                    Text(AureaText.t("social_comments")).font(.headline)
                    if items.isEmpty && !busy { Text(AureaText.t("social_no_comments")).foregroundStyle(AureaColors.lightTextMuted) }
                    ForEach(items) { c in VStack(alignment: .leading, spacing: 6) {
                        Button { openProfile(c.author.id) } label: { SocialAuthor(profile: c.author) }.buttonStyle(.plain)
                        if let parent = c.replyName {
                            Text(AureaText.t("social_reply_to", parent)).font(.caption).foregroundStyle(AureaColors.lightAccentInk)
                        }
                        Text(c.body).textSelection(.enabled)
                        HStack {
                            if replies {
                                Button(AureaText.t("social_reply")) { replyTo = c }.frame(minHeight: 44)
                                    .accessibilityIdentifier("social.comment.reply.\(c.id)")
                            }
                            if own?.id == c.author.id {
                                Button(AureaText.t("social_delete"), role: .destructive) { run {
                                    _ = try await api.call("/comments/\(c.id)", method: "DELETE", as: SocialDone.self)
                                    onCommentDelta(-1); try await load()
                                } }.frame(minHeight: 44)
                            } else {
                                Button(AureaText.t("mod_report")) { reporting = c }.frame(minHeight: 44)
                            }
                        }.disabled(busy)
                    }.padding(.leading, c.replyName == nil ? 0 : 16).id(c.id) }
                    if cursor != nil { Button(AureaText.t("social_more")) { run { try await load(more: true) } }.frame(minHeight: 44) }
                }.padding(20) }
                    .onChange(of: submittedComment) { id in
                        if let id { scroll.scrollTo(id, anchor: .bottom) }
                    }
                }
                if let parent = replyTo {
                    HStack {
                        Text(AureaText.t("social_reply_to", parent.author.name.isEmpty ? parent.author.username : parent.author.name))
                            .font(.caption).foregroundStyle(AureaColors.lightAccentInk)
                        Spacer()
                        Button(AureaText.t("common_cancel")) { replyTo = nil }.disabled(busy)
                    }.padding(.horizontal, 16)
                }
                HStack {
                    TextField(AureaText.t("social_comment_hint"), text: $text, axis: .vertical).lineLimit(1...3).textFieldStyle(.roundedBorder)
                        .focused($commentFieldFocused).accessibilityIdentifier("social.comment.body")
                    Button(AureaText.t("social_send")) { run {
                        let parent = replyTo
                        let message = text.trimmingCharacters(in: .whitespacesAndNewlines)
                        var fields = ["body": message]
                        if let parent { fields["replyTo"] = parent.id }
                        let result = try await api.call("/posts/\(post.id)/comments", method: "POST", body: fields, as: SocialDone.self)
                        commentFieldFocused = false
                        text = ""; replyTo = nil; onCommentDelta(1)
                        if cursor == nil { try await load() }
                        else if let id = result.id, let own {
                            items.append(SocialComment(id: id, body: message, createdAt: Date().timeIntervalSince1970 * 1000,
                                author: own, replyName: parent.map { $0.author.name.isEmpty ? $0.author.username : $0.author.name }))
                        }
                        submittedComment = result.id
                    } }.disabled(busy || text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || text.count > 1000).frame(minHeight: 44)
                }.padding(16)
            }.navigationTitle(AureaText.t("social_post_title")).navigationBarTitleDisplayMode(.inline)
                .toolbar { ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("editor_fechar")) { dismiss() }.disabled(busy) } }
        }.tint(AureaColors.lightAccentInk).interactiveDismissDisabled(busy).task { run { try await load() } }
            .confirmationDialog(AureaText.t("mod_report_title"),
                isPresented: Binding(get: { reporting != nil }, set: { if !$0 { reporting = nil } }),
                titleVisibility: .visible, presenting: reporting) { comment in
                ForEach(socialReportReasons, id: \.0) { reason in
                    Button(AureaText.t(reason.1)) { run {
                        _ = try await api.call("/reports", method: "POST", body: ["kind": "comment", "id": comment.id, "reason": reason.0], as: SocialDone.self)
                        model.toast = AureaText.t("mod_report_thanks")
                    } }
                }
            }
    }
    private func run(_ action: @escaping () async throws -> Void) {
        guard !busy else { return }; busy = true; error = nil
        Task { defer { busy = false }; do { try await action() } catch { self.error = (error as? SocialFailure)?.message ?? AureaText.t("social_error") } }
    }
    private func load(more: Bool = false) async throws {
        let result = try await api.call("/posts/\(post.id)/comments" + (more ? cursor.map { "?cursor=\(SocialAPI.query($0))" } ?? "" : ""), as: SocialPage<SocialComment>.self)
        let displayed = more ? Set(items.map(\.id)) : []
        items = more ? (items + result.items.filter { !displayed.contains($0.id) }).sorted {
            ($0.createdAt, $0.id) < ($1.createdAt, $1.id)
        } : result.items
        cursor = result.cursor
    }
}

@MainActor
private struct SocialPeople: View {
    let profileID: String; let type: String; let api: SocialAPI; let open: (String) -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var items: [SocialProfile] = []
    @State private var cursor: String?
    @State private var busy = false
    @State private var error = false
    var body: some View {
        NavigationStack { List {
            if busy { ProgressView() }
            if error { Button(AureaText.t("social_error")) { load() } }
            if items.isEmpty && !busy { Text(AureaText.t("social_empty")) }
            ForEach(items) { p in Button { open(p.id) } label: { SocialAuthor(profile: p) } }
            if cursor != nil { Button(AureaText.t("social_more")) { load(more: true) }.disabled(busy) }
        }.navigationTitle(AureaText.t(type == "followers" ? "social_followers" : "social_following"))
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("editor_fechar")) { dismiss() } } }
        }.tint(AureaColors.lightAccentInk).task { load() }
    }
    private func load(more: Bool = false) {
        guard !busy else { return }; busy = true; error = false
        Task { defer { busy = false }
            do {
                let r = try await api.call("/profiles/\(profileID)/\(type)" + (more ? cursor.map { "?cursor=\(SocialAPI.query($0))" } ?? "" : ""), as: SocialPage<SocialProfile>.self)
                items = more ? items + r.items : r.items; cursor = r.cursor
            } catch { self.error = true }
        }
    }
}

// =============================================================================
// Modelos (20/12/2026, par do TemplatesScreen.kt): edits e presets que a comunidade
// publicou, para baixar e usar totalmente editáveis. Lê o feed que já existe
// (GET /api/community/posts) com os filtros que o servidor indexa (category +
// popularity/created_at) e páginas pequenas (compact=1, 12 por vez): o D1 está perto
// do limite de leituras, então nada de varrer. Fica neste arquivo para usar a folha do
// post (SocialComments) e o compositor (SocialCompose) sem duplicar.
// =============================================================================
enum TemplateKind: String, CaseIterable {
    case edits = "project", effects = "preset"
    var titleKey: String { self == .edits ? "models_edits" : "models_effects" }
    var tag: String { self == .edits ? "models.kind.edits" : "models.kind.effects" }
}

enum TemplateSort: String, CaseIterable {
    case trending = "popular", recent = "newest"
    var titleKey: String { self == .trending ? "models_trending" : "models_recent" }
    var tag: String { self == .trending ? "models.sort.trending" : "models.sort.recent" }
}

/// O caminho de uma página de Modelos (relativo a /api/community).
func templatesPath(kind: TemplateKind, sort: TemplateSort, cursor: String?) -> String {
    "/posts?compact=1&sort=\(sort.rawValue)&category=\(kind.rawValue)" + (cursor.map { "&cursor=" + SocialAPI.query($0) } ?? "")
}

/// O título do cartão: a primeira linha do texto do post ou, sem texto, o nome do arquivo.
func templateTitle(_ post: SocialPost) -> String {
    if let line = post.body.split(whereSeparator: \.isNewline).map({ $0.trimmingCharacters(in: .whitespaces) }).first(where: { !$0.isEmpty }) {
        return line
    }
    return post.asset.map { ($0.name as NSString).deletingPathExtension } ?? ""
}

@MainActor
struct TemplatesView: View {
    @EnvironmentObject private var model: AureaModel
    @EnvironmentObject private var conta: ContaModel
    let onSignIn: () -> Void
    let onOpenProject: (ProjectFile) -> Void
    let onProfile: (String) -> Void
    @State private var kind: TemplateKind = .edits
    @State private var sort: TemplateSort = .trending
    @State private var items: [SocialPost] = []
    @State private var cursor: String?
    @State private var loading = false
    @State private var loadingMore = false
    @State private var error: String?
    @State private var reload = 0
    @State private var using: String?
    @State private var detail: SocialPost?
    @State private var afterDetail: (() -> Void)?
    @State private var reporting: SocialPost?
    @State private var composing = false
    @State private var api = SocialAPI(token: "")
    /// Model Edit by Aurea: os vídeos (1 a 8, na ordem escolhida), a pergunta da música e o seletor de áudio.
    @State private var modelEditPicking = false
    @State private var modelEditClips: [URL] = []
    @State private var modelEditAskMusic = false
    @State private var modelEditMusicPicking = false

    private var token: String { conta.sessao()?.token ?? "" }

    var body: some View {
        VStack(spacing: 0) {
            OmegaSubtabs(options: TemplateKind.allCases.map { (label: AureaText.t($0.titleKey), tag: $0.tag) },
                         selected: TemplateKind.allCases.firstIndex(of: kind) ?? 0) { index in
                let next = TemplateKind.allCases[index]
                if next != kind { kind = next; items = []; cursor = nil }
            }
            .padding(.top, 18)
            HStack(spacing: 8) {
                ForEach(TemplateSort.allCases, id: \.self) { option in
                    let on = option == sort
                    Button {
                        if !on { sort = option; items = []; cursor = nil }
                    } label: {
                        Text(AureaText.t(option.titleKey))
                            .font(.aurea(size: 14, weight: on ? .bold : .medium))
                            .foregroundStyle(on ? AureaColors.lightAccentInk : AureaColors.lightTextMuted)
                            .padding(.horizontal, 12).padding(.vertical, 6)
                            .background(on ? AureaColors.accentDim : .clear, in: RoundedRectangle(cornerRadius: 10))
                            .frame(minHeight: 48).contentShape(Rectangle())
                    }
                    .buttonStyle(AureaPressStyle(shrink: 1))
                    .accessibilityAddTraits(on ? [.isButton, .isSelected] : .isButton)
                    .accessibilityIdentifier(option.tag)
                }
                Spacer(minLength: 4)
                if !token.isEmpty { publishButton }
            }
            .padding(.leading, 16).padding(.trailing, 8).padding(.top, 4)
            // Modelo FIXO do app (não vem do servidor): fica no topo em qualquer filtro e sem conta.
            ModelEditCard {
                modelEditClips = []
                modelEditPicking = true
            }
            .padding(.horizontal, 16).padding(.top, 6).padding(.bottom, 4)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .accessibilityIdentifier("models.screen")
        .background(Color.clear.sheet(isPresented: $modelEditPicking, onDismiss: {
            if !modelEditClips.isEmpty { modelEditAskMusic = true }
        }) {
            ShellMediaPicker(selectionLimit: 8, filter: .videos) { items in
                modelEditClips = Array(items.filter { $0.1 }.map { $0.0 }.prefix(8))
                modelEditPicking = false
            }
        })
        .background(Color.clear.confirmationDialog(AureaText.t("modeledit_music_title"), isPresented: $modelEditAskMusic,
                                                   titleVisibility: .visible) {
            Button(AureaText.t("modeledit_music_pick")) { modelEditMusicPicking = true }
            Button(AureaText.t("modeledit_music_skip")) { startModelEdit(music: nil) }
            Button(AureaText.t("common_cancel"), role: .cancel) { modelEditClips = [] }
        } message: { Text(AureaText.t("modeledit_music_message")) })
        // O mesmo seletor de música do "Edit de música" da Home (arquivos de áudio).
        .background(Color.clear.fileImporter(isPresented: $modelEditMusicPicking, allowedContentTypes: [.audio]) { result in
            guard case .success(let url) = result else { modelEditClips = []; return }
            startModelEdit(music: url)
        })
        .task(id: "\(token)|\(kind.rawValue)|\(sort.rawValue)|\(reload)") { await loadFirst() }
        .sheet(item: $detail, onDismiss: { let action = afterDetail; afterDetail = nil; action?() }) { post in
            SocialComments(post: post, own: nil, replies: true, api: api,
                           openProfile: { id in afterDetail = { onProfile(id) }; detail = nil },
                           onCommentDelta: { delta in
                               if let i = items.firstIndex(where: { $0.id == post.id }) { items[i].comments = max(0, items[i].comments + delta) }
                           },
                           onDownload: { _ in afterDetail = { use(post) }; detail = nil },
                           menu: AnyView(reportMenu(post)))
                .presentationDetents([.large])
                .environmentObject(model)
        }
        .sheet(isPresented: $composing) {
            SocialCompose(api: api, feedFilters: false, canAnnounce: false, mediaPosts: true, initialCategory: .all,
                          initialPicker: kind.rawValue, titleKey: "models_publish") {
                composing = false; sort = .recent; reload += 1
            }.environmentObject(model)
        }
        .confirmationDialog(AureaText.t("mod_report_title"),
            isPresented: Binding(get: { reporting != nil }, set: { if !$0 { reporting = nil } }),
            titleVisibility: .visible, presenting: reporting) { post in
            ForEach(socialReportReasons, id: \.0) { reason in
                Button(AureaText.t(reason.1)) {
                    Task {
                        do {
                            _ = try await api.call("/reports", method: "POST", body: ["kind": "post", "id": post.id, "reason": reason.0], as: SocialDone.self)
                            model.toast = AureaText.t("mod_report_thanks")
                        } catch { model.toast = (error as? SocialFailure)?.message ?? AureaText.t("social_error") }
                    }
                }
            }
        }
    }

    @ViewBuilder private var content: some View {
        if token.isEmpty {
            message(CupertinoGlyph.PersonCropCircle, AureaText.t("models_sign_in"), AureaText.t("conta_entrar"), tag: "models.signIn", action: onSignIn)
        } else if loading && items.isEmpty {
            VStack {
                Spacer()
                ProgressView().tint(AureaColors.lightAccentInk)
                    .accessibilityLabel(AureaText.t("models_loading")).accessibilityIdentifier("models.loading")
                Spacer()
            }
        } else if let error, items.isEmpty {
            message(CupertinoGlyph.ExclamationmarkTriangle, error, AureaText.t("home_retry"), tag: "models.error") { reload += 1 }
        } else if items.isEmpty {
            message(CupertinoGlyph.SquareGrid2x2, AureaText.t("models_empty"), AureaText.t("models_publish"), tag: "models.empty") { composing = true }
        } else {
            ScrollView {
                LazyVGrid(columns: [GridItem(.adaptive(minimum: 156), spacing: 12)], spacing: 12) {
                    ForEach(items) { post in card(post) }
                }
                .padding(.horizontal, 16).padding(.top, 8)
                if cursor != nil || error != nil {
                    Group {
                        if error != nil {
                            Button(AureaText.t("home_retry")) { error = nil; Task { await loadMore() } }
                                .frame(minHeight: 48).accessibilityIdentifier("models.more.retry")
                        } else {
                            // Só carrega a próxima página quando a pessoa chega ao fim da grade.
                            ProgressView().tint(AureaColors.lightAccentInk).frame(minHeight: 56)
                                .task(id: cursor) { await loadMore() }
                        }
                    }.frame(maxWidth: .infinity)
                }
                Color.clear.frame(height: 24)
            }
            .refreshable { reload += 1 }
            .accessibilityIdentifier("models.grid")
        }
    }

    private var publishButton: some View {
        Button { composing = true } label: {
            HStack(spacing: 6) {
                CupertinoGlyph.text(CupertinoGlyph.PlusSquare, size: 16, color: AureaColors.lightAccentInk).accessibilityHidden(true)
                Text(AureaText.t("models_publish")).font(.aurea(size: 13, weight: .semibold))
                    .foregroundStyle(AureaColors.lightText).lineLimit(1).frame(maxWidth: 140)
            }
            .padding(.horizontal, 10).frame(minHeight: 44)
            .background(AureaColors.lightSurface, in: RoundedRectangle(cornerRadius: 11))
        }
        .buttonStyle(AureaPressStyle())
        .accessibilityLabel(AureaText.t("models_publish"))
        .accessibilityIdentifier("models.publish")
    }

    private func message(_ glyph: Character, _ text: String, _ action: String, tag: String, action run: @escaping () -> Void) -> some View {
        ScrollView {
            VStack(spacing: 14) {
                CupertinoGlyph.text(glyph, size: 44, color: AureaColors.lightTextMuted).accessibilityHidden(true)
                Text(text).font(OmegaHomeType.body).foregroundStyle(AureaColors.lightTextMuted)
                    .multilineTextAlignment(.center).frame(maxWidth: 320)
                Button(action: run) {
                    Text(action).font(.aurea(size: 15, weight: .semibold)).foregroundStyle(AureaColors.lightAccentInk)
                        .frame(minHeight: 48).contentShape(Rectangle())
                }.buttonStyle(.plain).accessibilityIdentifier("\(tag).action")
            }.frame(maxWidth: .infinity).padding(.top, 96).padding(24)
        }
        .refreshable { if !token.isEmpty { reload += 1 } }
        .accessibilityIdentifier(tag)
    }

    /// Cartão: a mídia do post (vídeo ou imagem; sem mídia, o ícone do tipo), título, autor,
    /// curtidas e "Usar". Tocar na mídia abre o post (detalhes e comentários).
    private func card(_ post: SocialPost) -> some View {
        let title = templateTitle(post)
        let author = post.author.username.isEmpty ? post.author.name : "@\(post.author.username)"
        return VStack(alignment: .leading, spacing: 0) {
            Group {
                if let media = post.media {
                    SocialPostMedia(asset: media, api: api, caption: [title, author].filter { !$0.isEmpty }.joined(separator: ", "),
                                    onOpen: { detail = post })
                } else {
                    Button { detail = post } label: {
                        VStack(spacing: 8) {
                            CupertinoGlyph.text(post.category == "preset" ? CupertinoGlyph.Sparkles : CupertinoGlyph.RectangleStack,
                                                size: 32, color: AureaColors.lightAccentInk)
                            if let asset = post.asset {
                                Text(asset.name).font(OmegaHomeType.meta).foregroundStyle(AureaColors.lightTextMuted)
                                    .lineLimit(2).multilineTextAlignment(.center)
                            }
                        }
                        .padding(12).frame(maxWidth: .infinity, maxHeight: .infinity)
                        .aspectRatio(1, contentMode: .fit)
                        .background(AureaColors.lightAccentInk.opacity(0.10)).contentShape(Rectangle())
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel([title, author].filter { !$0.isEmpty }.joined(separator: ", "))
                    .accessibilityHint(AureaText.t("social_open_post"))
                }
            }
            VStack(alignment: .leading, spacing: 4) {
                if !title.isEmpty {
                    Text(title).font(.aurea(size: 14, weight: .bold)).foregroundStyle(AureaColors.lightText).lineLimit(2)
                        .accessibilityHidden(true)
                }
                HStack(spacing: 6) {
                    SocialAvatar(profile: post.author, size: 20)
                    Text(author).font(OmegaHomeType.meta).foregroundStyle(AureaColors.lightTextMuted).lineLimit(1)
                }.accessibilityHidden(true)
                HStack(spacing: 4) {
                    AureaSymbol(systemName: post.liked ? "heart.fill" : "heart").font(.system(size: 13))
                        .foregroundStyle(post.liked ? AureaColors.lightAccentInk : AureaColors.lightTextMuted)
                    Text("\(post.likes)").font(OmegaHomeType.meta).foregroundStyle(AureaColors.lightTextMuted)
                    Spacer(minLength: 4)
                    if post.asset != nil { useButton(post, name: title.isEmpty ? (post.asset?.name ?? "") : title) }
                }
                .accessibilityElement(children: .contain)
            }
            .padding(.horizontal, 10).padding(.top, 8).padding(.bottom, 10)
        }
        .background(AureaColors.lightSurface)
        .clipShape(RoundedRectangle(cornerRadius: 16))
        .omegaShadow(12, AureaColors.homeShadowSoft)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("models.card.\(post.id)")
    }

    private func useButton(_ post: SocialPost, name: String) -> some View {
        let busy = using == post.id
        return Button { use(post) } label: {
            Group {
                if busy { ProgressView().tint(AureaColors.onAccent) }
                else { Text(AureaText.t("models_use")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.onAccent) }
            }
            .padding(.horizontal, 14).padding(.vertical, 7)
            .background(using == nil || busy ? AureaColors.accent : AureaColors.accentDim, in: RoundedRectangle(cornerRadius: 10))
            .frame(minHeight: 44).contentShape(Rectangle())
        }
        .buttonStyle(AureaPressStyle())
        .disabled(using != nil)
        .accessibilityLabel(AureaText.t("models_use_a11y", name))
        .accessibilityIdentifier("models.use.\(post.id)")
    }

    private func reportMenu(_ post: SocialPost) -> some View {
        Menu {
            Button { afterDetail = { reporting = post }; detail = nil } label: { Label(AureaText.t("mod_report"), systemImage: "flag") }
        } label: {
            AureaSymbol(systemName: "ellipsis").font(.system(size: 21, weight: AureaIconWeight.symbol))
                .foregroundStyle(AureaColors.lightTextMuted).frame(width: 44, height: 44).contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(AureaText.t("mod_more_actions"))
        .accessibilityIdentifier("social.more.\(post.id)")
    }

    private func failure(_ error: Error) -> String {
        let network: [URLError.Code] = [.notConnectedToInternet, .timedOut, .cannotFindHost, .cannotConnectToHost,
                                        .networkConnectionLost, .dnsLookupFailed, .dataNotAllowed, .internationalRoamingOff]
        if (error as? SocialFailure)?.code == "unauthorized" { return AureaText.t("social_session_error") }
        if let url = error as? URLError, network.contains(url.code) { return AureaText.t("conta_erro_rede") }
        return AureaText.t("models_error")
    }

    /// A primeira página (troca de filtro, ordem, conta ou "tentar de novo"); o `.task(id:)` cancela a anterior.
    private func loadFirst() async {
        api = SocialAPI(token: token)
        guard !token.isEmpty else { items = []; cursor = nil; return }
        loading = true; error = nil
        defer { loading = false }
        do {
            let page = try await api.call(templatesPath(kind: kind, sort: sort, cursor: nil), as: SocialPage<SocialPost>.self)
            try Task.checkCancellation()
            items = page.items; cursor = page.cursor
        } catch {
            if !Task.isCancelled { self.error = failure(error) }
        }
    }

    private func loadMore() async {
        guard let after = cursor, !loading, !loadingMore, error == nil else { return }
        let k = kind, s = sort
        loadingMore = true
        defer { loadingMore = false }
        do {
            let page = try await api.call(templatesPath(kind: k, sort: s, cursor: after), as: SocialPage<SocialPost>.self)
            guard k == kind, s == sort, !Task.isCancelled else { return }
            let shown = Set(items.map(\.id))
            items += page.items.filter { !shown.contains($0.id) }
            cursor = page.cursor
        } catch {
            if !Task.isCancelled { self.error = failure(error) }
        }
    }

    /// Model Edit by Aurea: projeto novo com a música (opcional) e os clipes; o motor monta (ModelEditState).
    private func startModelEdit(music: URL?) {
        let clips = modelEditClips
        modelEditClips = []
        guard !clips.isEmpty else { return }
        model.modelEdit.create(model: model, clips: clips, music: music)
    }

    private func use(_ post: SocialPost) {
        guard let asset = post.asset, using == nil else { return }
        using = post.id
        Task {
            defer { using = nil }
            do { try await importSocialAsset(model: model, api: api, asset: asset, onProject: onOpenProject) }
            catch { model.toast = AureaText.t("models_use_failed") }
        }
    }
}

/// "Model Edit by Aurea": o modelo embutido no app, no topo da aba Modelos (o par do cartão
/// do Android). Sem imagem própria: o ícone de mágica sobre o gradiente do acento.
/// O preview do Model Edit by Aurea: data asset `modeledit` (Assets.xcassets), copiado
/// uma vez para um arquivo que o AVPlayer abre (o mesmo caminho dos vídeos da Home).
enum ModelEditPreviewVideo {
    static let url: URL? = {
        guard let data = NSDataAsset(name: "modeledit")?.data else { return nil }
        let file = FileManager.default.temporaryDirectory.appendingPathComponent("aurea-modeledit.mp4")
        if (try? Data(contentsOf: file)) != data { try? data.write(to: file, options: .atomic) }
        return FileManager.default.fileExists(atPath: file.path) ? file : nil
    }()
}

private struct ModelEditCard: View {
    let onUse: () -> Void

    var body: some View {
        let title = AureaText.t("modeledit_title")
        HStack(alignment: .center, spacing: 12) {
            // O preview da edit (3:4, mudo, em laço); sem o data asset, a varinha no gradiente.
            ZStack {
                LinearGradient(colors: [AureaColors.accent, AureaColors.accent.opacity(0.55)],
                               startPoint: .topLeading, endPoint: .bottomTrailing)
                if let url = ModelEditPreviewVideo.url {
                    HomeLoopingVideo(url: url)
                } else {
                    CupertinoGlyph.text(CupertinoGlyph.WandStars, size: 26, color: AureaColors.onAccent)
                }
            }
            .frame(width: 96, height: 128)
            .clipShape(RoundedRectangle(cornerRadius: 12))
            .accessibilityHidden(true)
            .accessibilityIdentifier("models.modelEdit.preview")
            VStack(alignment: .leading, spacing: 3) {
                Text(title).font(.aurea(size: 15, weight: .bold)).foregroundStyle(AureaColors.lightText).lineLimit(1)
                Text(AureaText.t("modeledit_subtitle")).font(OmegaHomeType.meta).foregroundStyle(AureaColors.lightTextMuted)
                    .lineLimit(3).fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .accessibilityElement(children: .combine)
            Button(action: onUse) {
                Text(AureaText.t("models_use")).font(.aurea(size: 13, weight: .bold)).foregroundStyle(AureaColors.onAccent)
                    .padding(.horizontal, 14).padding(.vertical, 7)
                    .background(AureaColors.accent, in: RoundedRectangle(cornerRadius: 10))
                    .frame(minHeight: 44).contentShape(Rectangle())
            }
            .buttonStyle(AureaPressStyle())
            .accessibilityLabel(AureaText.t("models_use_a11y", title))
            .accessibilityIdentifier("models.use.modelEdit")
        }
        .padding(12)
        .background(AureaColors.lightSurface)
        .clipShape(RoundedRectangle(cornerRadius: 16))
        .omegaShadow(12, AureaColors.homeShadowSoft)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("models.modelEdit")
    }
}
