import SwiftUI
import PhotosUI
import UniformTypeIdentifiers
import ImageIO

// 1.1.5: o perfil da Comunidade (par de ProfileScreen.kt no Android). Banner, foto
// sobreposta, bio, contadores, destaques e as publicações em grade ou lista.

let socialProfileColumns = 3
private let profileBannerRatio: CGFloat = 3
private let profileAvatarSize: CGFloat = 88
private let profileBioLimit = 240
private let profileNameLimit = 50
private let profileGifLimit = 5 * 1024 * 1024

/// Uma linha da grade de publicações.
struct SocialPostRow: Identifiable {
    let posts: [SocialPost]
    var id: String { posts.first?.id ?? "" }
    static func rows(_ posts: [SocialPost]) -> [SocialPostRow] {
        stride(from: 0, to: posts.count, by: socialProfileColumns).map {
            SocialPostRow(posts: Array(posts[$0..<min($0 + socialProfileColumns, posts.count)]))
        }
    }
}

// MARK: - Banner

/// O GIF quadro a quadro pelo ImageIO: só o quadro atual fica na memória.
private struct ProfileGif: UIViewRepresentable {
    let file: URL
    let playing: Bool

    func makeCoordinator() -> Coordinator { Coordinator() }
    func makeUIView(context: Context) -> UIImageView {
        let view = UIImageView()
        view.contentMode = .scaleAspectFill
        view.clipsToBounds = true
        view.isUserInteractionEnabled = false
        return view
    }
    func updateUIView(_ view: UIImageView, context: Context) {
        context.coordinator.update(view, file: file, playing: playing)
    }
    func sizeThatFits(_ proposal: ProposedViewSize, uiView: UIImageView, context: Context) -> CGSize? {
        proposal.replacingUnspecifiedDimensions()
    }
    static func dismantleUIView(_ view: UIImageView, coordinator: Coordinator) { coordinator.stop() }

    @MainActor
    final class Coordinator {
        private var file: URL?
        private var frame = 0
        private var run = 0
        private var playing = false

        func update(_ view: UIImageView, file: URL, playing: Bool) {
            if self.file != file { stop(); self.file = file; frame = 0; view.image = nil }
            guard self.playing != playing else { return }
            if playing { start(view, file: file) } else { stop() }
        }
        /// O ImageIO só para de dentro do bloco: o próximo quadro vê o número trocado e encerra.
        func stop() { run += 1; playing = false }

        private func start(_ view: UIImageView, file: URL) {
            run += 1; playing = true
            let current = run
            let options: [CFString: Any] = [
                kCGImageAnimationStartIndex: frame,
                kCGImageAnimationLoopCount: Double.infinity,
            ]
            _ = CGAnimateImageAtURLWithBlock(file as CFURL, options as CFDictionary) { [weak self, weak view] index, image, stop in
                guard let self, let view, self.run == current else { stop.pointee = true; return }
                self.frame = index
                view.image = UIImage(cgImage: image)
            }
        }
    }
}

/// A arte do banner a partir do arquivo; sem arquivo, o degradê do tema.
private struct ProfileBannerArtwork: View {
    let file: URL?
    let animated: Bool
    let playing: Bool
    @State private var still: UIImage?
    var body: some View {
        Color.clear
            .aspectRatio(profileBannerRatio, contentMode: .fit)
            .overlay {
                ZStack {
                    LinearGradient(colors: [AureaColors.lightAccentInk.opacity(0.34), AureaColors.lightAccentInk.opacity(0.10)],
                                   startPoint: .topLeading, endPoint: .bottomTrailing)
                    if let still { Image(uiImage: still).resizable().scaledToFill() }
                    if let file, animated { ProfileGif(file: file, playing: playing) }
                }
            }
            .clipped()
            .contentShape(Rectangle())
            .task(id: file) {
                still = nil
                guard let file else { return }
                let side = DeviceMemoryClass.low ? 720 : 1280
                let pixels = await Task.detached(priority: .utility) { profileThumbnail(file, side: side) }.value
                guard !Task.isCancelled, let pixels else { return }
                still = UIImage(cgImage: pixels)
            }
    }
}

private func profileThumbnail(_ file: URL, side: Int) -> CGImage? {
    guard let source = CGImageSourceCreateWithURL(file as CFURL, nil) else { return nil }
    return CGImageSourceCreateThumbnailAtIndex(source, 0, [
        kCGImageSourceCreateThumbnailFromImageAlways: true,
        kCGImageSourceCreateThumbnailWithTransform: true,
        kCGImageSourceThumbnailMaxPixelSize: side,
    ] as CFDictionary)
}

@MainActor
private struct ProfileBanner: View {
    let banner: SocialBanner?
    let api: SocialAPI
    let active: Bool
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.scenePhase) private var scenePhase
    @State private var file: URL?
    @State private var paused = false
    @State private var visible = false
    /// Aparelho fraco ou Reduzir Movimento: o banner animado fica no primeiro quadro.
    private var moves: Bool { banner?.animated == true && !reduceMotion && !DeviceMemoryClass.low }
    private var artwork: some View {
        ProfileBannerArtwork(file: file, animated: moves,
                             playing: moves && active && visible && !paused && scenePhase == .active)
    }
    var body: some View {
        Group {
            if moves {
                // Tocar pausa a animação (quem se incomoda com movimento não depende do ajuste do sistema).
                Button { paused.toggle() } label: { artwork }
                    .buttonStyle(.plain)
                    .accessibilityLabel(AureaText.t("profile_banner_a11y"))
                    .accessibilityHint(AureaText.t(paused ? "profile_banner_play" : "profile_banner_pause"))
            } else if banner != nil {
                artwork.accessibilityElement(children: .ignore)
                    .accessibilityLabel(AureaText.t("profile_banner_a11y")).accessibilityAddTraits(.isImage)
            } else {
                artwork.accessibilityHidden(true)
            }
        }
        .accessibilityIdentifier("social.banner")
        .onAppear { visible = true }
        .onDisappear { visible = false }
        .task(id: banner?.id) {
            file = nil; paused = false
            guard let banner else { return }
            let saved = try? await api.bannerFile(banner)
            if !Task.isCancelled { file = saved }
        }
    }
}

// MARK: - Cabeçalho

@MainActor
struct SocialProfileHeader: View {
    let profile: SocialProfile
    let api: SocialAPI
    let own: Bool
    let busy: Bool
    let canVerify: Bool
    let animateBanner: Bool
    let onPeople: (String) -> Void
    let onEdit: () -> Void
    let onCompose: () -> Void
    let onFollow: () -> Void
    let onBlock: () -> Void
    let onReport: (String) -> Void
    let onVerify: () -> Void
    @State private var confirmingBlock = false
    @State private var reporting = false
    private var name: String {
        if !profile.name.isEmpty { return profile.name }
        return profile.username.isEmpty ? AureaText.t("social_profile") : profile.username
    }
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            artwork
            VStack(alignment: .leading, spacing: AureaDims.s3) {
                identity
                if let bio = profile.bio, !bio.isEmpty {
                    Text(bio).fixedSize(horizontal: false, vertical: true).accessibilityIdentifier("social.bio")
                }
                counters
                actions
            }
            .padding(.horizontal, AureaDims.s4).padding(.top, AureaDims.s2).padding(.bottom, AureaDims.s4)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(AureaColors.lightSurface)
        .alert(AureaText.t("mod_block"), isPresented: $confirmingBlock) {
            Button(AureaText.t("mod_block"), role: .destructive, action: onBlock)
            Button(AureaText.t("editor_fechar"), role: .cancel) {}
        } message: {
            Text(AureaText.t("mod_block_confirm", profile.username.isEmpty ? profile.name : profile.username))
        }
        .confirmationDialog(AureaText.t("mod_report_title"), isPresented: $reporting, titleVisibility: .visible) {
            ForEach(socialReportReasons, id: \.0) { reason in
                Button(AureaText.t(reason.1)) { onReport(reason.0) }
            }
        }
    }

    private var artwork: some View {
        ProfileBanner(banner: profile.banner, api: api, active: animateBanner)
            .padding(.bottom, profileAvatarSize / 2)
            .overlay(alignment: .bottomLeading) {
                SocialAvatar(profile: profile, size: profileAvatarSize)
                    .padding(AureaDims.s1).background(AureaColors.lightSurface, in: Circle())
                    .accessibilityElement(children: .ignore)
                    .accessibilityLabel(AureaText.t("profile_photo_a11y", name)).accessibilityAddTraits(.isImage)
                    .padding(.leading, AureaDims.s4)
            }
            .overlay(alignment: .bottomTrailing) {
                if !own || canVerify { menu.padding(.trailing, AureaDims.s1) }
            }
    }

    private var menu: some View {
        Menu {
            if canVerify {
                Button(action: onVerify) { Label(AureaText.t("social_verification"), systemImage: "checkmark.seal") }
            }
            if !own {
                Button { reporting = true } label: { Label(AureaText.t("mod_report_profile"), systemImage: "flag") }
                if profile.blocked == true {
                    Button(action: onBlock) { Label(AureaText.t("mod_unblock"), systemImage: "hand.raised") }
                } else {
                    Button(role: .destructive) { confirmingBlock = true } label: {
                        Label(AureaText.t("mod_block"), systemImage: "hand.raised")
                    }
                }
            }
        } label: {
            AureaSymbol(systemName: "ellipsis").font(.system(size: AureaDims.iconMd, weight: AureaIconWeight.symbol))
                .frame(width: AureaDims.minTap, height: AureaDims.minTap).contentShape(Rectangle())
        }
        .buttonStyle(.plain).disabled(busy)
        .accessibilityLabel(AureaText.t("mod_more_actions")).accessibilityIdentifier("social.profile.more")
    }

    private var identity: some View {
        VStack(alignment: .leading, spacing: 2) {
            HStack(spacing: AureaDims.s1) {
                Text(name).font(.title2.weight(.bold)).lineLimit(2).accessibilityAddTraits(.isHeader)
                SocialBadge(value: profile.verification)
            }
            if profile.username.isEmpty {
                Text(AureaText.t("social_profile_required")).font(.subheadline).foregroundStyle(AureaColors.lightTextMuted)
            } else {
                // "@nome" é sempre da esquerda para a direita, também em árabe.
                Text(verbatim: "@\(profile.username)").font(.subheadline).foregroundStyle(AureaColors.lightTextMuted)
                    .lineLimit(1).environment(\.layoutDirection, .leftToRight)
            }
        }
    }

    private var counters: some View {
        HStack(alignment: .top, spacing: AureaDims.s2) {
            counter(profile.posts ?? 0, "profile_posts").accessibilityElement(children: .combine)
            Button { onPeople("followers") } label: { counter(profile.followers ?? 0, "social_followers") }
                .accessibilityIdentifier("social.followers")
            Button { onPeople("following") } label: { counter(profile.following ?? 0, "social_following") }
                .accessibilityIdentifier("social.following")
        }.buttonStyle(.plain).disabled(busy)
    }

    private func counter(_ value: Int, _ label: String) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(value, format: .number).font(.headline)
            Text(AureaText.t(label)).font(.caption).foregroundStyle(AureaColors.lightTextMuted).lineLimit(2)
        }
        .frame(maxWidth: .infinity, minHeight: AureaDims.minTap, alignment: .leading)
        .contentShape(Rectangle())
    }

    @ViewBuilder private var actions: some View {
        if own {
            HStack(spacing: AureaDims.s2) {
                Button(action: onEdit) { actionLabel("social_edit_profile") }
                    .buttonStyle(.bordered).accessibilityIdentifier("social.edit")
                Button(action: onCompose) { actionLabel("social_create_post") }
                    .buttonStyle(.borderedProminent).tint(AureaColors.accent).foregroundStyle(AureaColors.onAccent)
                    .accessibilityIdentifier("social.compose")
            }.disabled(busy)
        } else if profile.blocked == true {
            // Bloqueado: o servidor já desfez o seguir e esconde o conteúdo dos dois lados.
            Text(AureaText.t("mod_blocked_note")).font(.subheadline).foregroundStyle(AureaColors.lightTextMuted)
                .accessibilityIdentifier("social.blocked")
            Button(action: onBlock) { actionLabel("mod_unblock") }
                .buttonStyle(.bordered).disabled(busy).accessibilityIdentifier("social.unblock")
        } else if profile.followed == true {
            Button(action: onFollow) { actionLabel("social_unfollow") }
                .buttonStyle(.bordered).disabled(busy).accessibilityIdentifier("social.follow")
        } else {
            Button(action: onFollow) { actionLabel("social_follow") }
                .buttonStyle(.borderedProminent).tint(AureaColors.accent).foregroundStyle(AureaColors.onAccent)
                .disabled(busy).accessibilityIdentifier("social.follow")
        }
    }

    private func actionLabel(_ key: String) -> some View {
        Text(AureaText.t(key)).multilineTextAlignment(.center).frame(maxWidth: .infinity, minHeight: 32)
    }
}

// MARK: - Destaques e publicações

@MainActor
struct SocialPostTile: View {
    let post: SocialPost
    let api: SocialAPI
    let onOpen: () -> Void
    var body: some View {
        if let media = post.media {
            SocialPostMedia(asset: media, api: api, small: true, caption: post.body.isEmpty ? media.name : post.body, onOpen: onOpen)
        } else {
            Button(action: onOpen) {
                Color.clear.aspectRatio(1, contentMode: .fit)
                    .overlay(alignment: .leading) {
                        VStack(alignment: .leading, spacing: AureaDims.s1) {
                            if let asset = post.asset {
                                AureaSymbol(systemName: asset.kind == "project" ? "square.stack" : "sparkles")
                                    .foregroundStyle(AureaColors.lightAccentInk).accessibilityHidden(true)
                            }
                            Text(post.body.isEmpty ? (post.asset?.name ?? "") : post.body)
                                .font(.caption).multilineTextAlignment(.leading).lineLimit(post.asset == nil ? 5 : 3)
                        }.padding(AureaDims.s2)
                    }
                    .background(AureaColors.lightAccentInk.opacity(0.10))
                    .clipped().contentShape(Rectangle())
            }.buttonStyle(.plain).accessibilityHint(AureaText.t("social_open_post"))
        }
    }
}

@MainActor
struct SocialHighlights: View {
    let posts: [SocialPost]
    let api: SocialAPI
    let onOpen: (SocialPost) -> Void
    var body: some View {
        VStack(alignment: .leading, spacing: AureaDims.s2) {
            HStack(spacing: AureaDims.s1) {
                AureaSymbol(systemName: "star.fill").font(.caption).foregroundStyle(AureaColors.lightAccentInk).accessibilityHidden(true)
                Text(AureaText.t("profile_highlights")).font(.headline).accessibilityAddTraits(.isHeader)
            }
            if posts.isEmpty {
                Text(AureaText.t("profile_highlights_hint")).font(.subheadline).foregroundStyle(AureaColors.lightTextMuted)
            } else {
                HStack(alignment: .top, spacing: AureaDims.s2) {
                    ForEach(posts.prefix(socialProfileColumns)) { post in
                        VStack(alignment: .leading, spacing: AureaDims.s1) {
                            SocialPostTile(post: post, api: api) { onOpen(post) }
                                .clipShape(RoundedRectangle(cornerRadius: AureaDims.radiusMd))
                                .accessibilityIdentifier("social.highlighted.\(post.id)")
                            // A legenda já é lida na miniatura.
                            if post.media != nil && !post.body.isEmpty {
                                Text(post.body).font(.caption).foregroundStyle(AureaColors.lightTextMuted).lineLimit(2).accessibilityHidden(true)
                            }
                        }.frame(maxWidth: .infinity, alignment: .leading)
                    }
                    ForEach(0..<max(0, socialProfileColumns - posts.count), id: \.self) { _ in
                        Color.clear.frame(maxWidth: .infinity, maxHeight: 1)
                    }
                }
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(.horizontal, AureaDims.s4).padding(.vertical, AureaDims.s2)
    }
}

struct SocialPostsTitle: View {
    @Binding var grid: Bool
    var body: some View {
        HStack(spacing: 0) {
            Text(AureaText.t("profile_posts")).font(.headline).accessibilityAddTraits(.isHeader)
            Spacer(minLength: AureaDims.s1)
            option(true, "square.grid.2x2", "profile_view_grid")
            option(false, "line.3.horizontal", "profile_view_list")
        }.buttonStyle(.plain).padding(.leading, AureaDims.s4).padding(.trailing, AureaDims.s1)
    }
    private func option(_ value: Bool, _ symbol: String, _ label: String) -> some View {
        Button { grid = value } label: {
            AureaSymbol(systemName: symbol).font(.system(size: AureaDims.iconMd, weight: AureaIconWeight.symbol))
                .foregroundStyle(grid == value ? AureaColors.lightAccentInk : AureaColors.lightTextMuted)
                .frame(width: AureaDims.minTap, height: AureaDims.minTap).contentShape(Rectangle())
        }
        .accessibilityLabel(AureaText.t(label)).accessibilityAddTraits(grid == value ? .isSelected : [])
        .accessibilityIdentifier(value ? "social.view.grid" : "social.view.list")
    }
}

// MARK: - Editar perfil

/// GIF como está na galeria (o servidor confere duração e lados).
private struct ProfileGifFile: Transferable {
    let url: URL
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .gif) { SentTransferredFile($0.url) } importing: { received in
            ProfileGifFile(url: try copySocialMedia(received.file, maxBytes: profileGifLimit, extension: "gif"))
        }
    }
}

@MainActor
struct SocialEditProfile: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    let profile: SocialProfile
    let api: SocialAPI
    let profileMedia: Bool
    let saved: (SocialProfile) -> Void
    @State private var username: String
    @State private var name: String
    @State private var bio: String
    // O que vai no PUT: o id atual, nulo quando foi removido; o arquivo novo só sobe ao salvar.
    @State private var avatar: String?
    @State private var banner: SocialBanner?
    @State private var photo: Data?
    @State private var art: URL?
    @State private var artAnimated = false
    @State private var sentArt: URL?
    @State private var savedBanner: URL?
    @State private var selectedPhoto: PhotosPickerItem?
    @State private var selectedBanner: PhotosPickerItem?
    @State private var temporary: [URL] = []
    @State private var busy = false
    @State private var error: String?

    init(profile: SocialProfile, api: SocialAPI, profileMedia: Bool, saved: @escaping (SocialProfile) -> Void) {
        self.profile = profile
        self.api = api
        self.profileMedia = profileMedia
        self.saved = saved
        _username = State(initialValue: profile.username)
        _name = State(initialValue: profile.name)
        _bio = State(initialValue: profile.bio ?? "")
        _avatar = State(initialValue: profile.avatar)
        _banner = State(initialValue: profile.banner)
    }

    /// O servidor conta pontos de código, não letras desenhadas.
    private var bioCount: Int { bio.unicodeScalars.count }
    private var valid: Bool {
        username.range(of: "^[a-zA-Z0-9_]{3,24}$", options: .regularExpression) != nil
            && !name.trimmingCharacters(in: .whitespaces).isEmpty
            && name.unicodeScalars.count <= profileNameLimit && bioCount <= profileBioLimit
    }

    var body: some View {
        NavigationStack {
            Form {
                Section(footer: Text(profileMedia ? AureaText.t("profile_banner_hint") : "")) {
                    preview.listRowInsets(EdgeInsets())
                    if profileMedia { bannerButtons }
                    photoButtons
                }
                Section(footer: Text(AureaText.t("social_profile_hint"))) {
                    TextField(AureaText.t("social_name"), text: $name).accessibilityIdentifier("social.name")
                    TextField(AureaText.t("social_username"), text: $username).textInputAutocapitalization(.never)
                        .autocorrectionDisabled().accessibilityIdentifier("social.username")
                }
                Section {
                    TextField(AureaText.t("social_bio"), text: $bio, axis: .vertical).lineLimit(3...6)
                        .accessibilityIdentifier("social.bio.field")
                    Text(verbatim: "\(bioCount)/\(profileBioLimit)").font(.caption)
                        .foregroundStyle(bioCount > profileBioLimit ? AureaColors.lightDanger : AureaColors.lightTextMuted)
                        .environment(\.layoutDirection, .leftToRight)
                        .accessibilityLabel(AureaText.t("profile_bio_count", bioCount, profileBioLimit))
                }
                if let error { Text(error).foregroundStyle(AureaColors.lightDanger).accessibilityIdentifier("social.edit.error") }
                Button { save() } label: { if busy { ProgressView() } else { Text(AureaText.t("social_save")) } }
                    .disabled(busy || !valid).accessibilityIdentifier("social.save")
            }
            .navigationTitle(AureaText.t("social_edit_profile")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(AureaText.t("editor_fechar")) { dismiss() }.disabled(busy) } }
        }
        .tint(AureaColors.lightAccentInk).interactiveDismissDisabled(busy)
        .task(id: banner?.id) {
            guard art == nil else { return }
            savedBanner = nil
            guard let banner else { return }
            let file = try? await api.bannerFile(banner)
            if !Task.isCancelled { savedBanner = file }
        }
        .task(id: selectedPhoto) { await loadPhoto() }
        .task(id: selectedBanner) { await loadBanner() }
        .onDisappear { if !busy { for file in temporary { try? FileManager.default.removeItem(at: file) } } }
    }

    /// A prévia: banner e foto como vão aparecer no perfil.
    private var preview: some View {
        let animated = art == nil ? banner?.animated == true : artAnimated
        let moves = animated && !reduceMotion && !DeviceMemoryClass.low
        var shown = profile
        shown.avatar = avatar
        return Group {
            if profileMedia {
                ProfileBannerArtwork(file: art ?? savedBanner, animated: moves, playing: moves)
                    .padding(.bottom, profileAvatarSize / 2)
                    .overlay(alignment: .bottomLeading) { previewPhoto(shown).padding(.leading, AureaDims.s3) }
            } else { previewPhoto(shown).padding(.leading, AureaDims.s3) }
        }.padding(.bottom, AureaDims.s2).accessibilityHidden(true)
    }

    private func previewPhoto(_ shown: SocialProfile) -> some View {
        Group {
            if let photo, let image = UIImage(data: photo) {
                Image(uiImage: image).resizable().scaledToFill()
                    .frame(width: profileAvatarSize, height: profileAvatarSize).clipShape(Circle())
            } else { SocialAvatar(profile: shown, size: profileAvatarSize) }
        }.padding(AureaDims.s1).background(AureaColors.lightSurface, in: Circle())
    }

    @ViewBuilder private var bannerButtons: some View {
        PhotosPicker(selection: $selectedBanner, matching: .images, preferredItemEncoding: .current) {
            Label(AureaText.t("profile_change_banner"), systemImage: "photo")
        }.disabled(busy).accessibilityIdentifier("social.banner.change")
        if art != nil || banner != nil {
            Button(role: .destructive) { art = nil; banner = nil; savedBanner = nil; selectedBanner = nil } label: {
                Label(AureaText.t("profile_remove_banner"), systemImage: "trash")
            }.disabled(busy).accessibilityIdentifier("social.banner.remove")
        }
    }

    @ViewBuilder private var photoButtons: some View {
        PhotosPicker(selection: $selectedPhoto, matching: .images) {
            Label(AureaText.t("social_photo"), systemImage: "person.crop.circle")
        }.disabled(busy).accessibilityIdentifier("social.photo.change")
        if photo != nil || avatar != nil {
            Button(role: .destructive) { photo = nil; avatar = nil; selectedPhoto = nil } label: {
                Label(AureaText.t("profile_remove_photo"), systemImage: "trash")
            }.disabled(busy).accessibilityIdentifier("social.photo.remove")
        }
    }

    private func loadPhoto() async {
        guard let item = selectedPhoto else { return }
        busy = true; error = nil
        defer { busy = false }
        do {
            guard let data = try await item.loadTransferable(type: Data.self) else { throw SocialFailure(code: "invalid_image") }
            photo = try await Task.detached(priority: .userInitiated) {
                guard let source = CGImageSourceCreateWithData(data as CFData, nil),
                      let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                        kCGImageSourceCreateThumbnailFromImageAlways: true,
                        kCGImageSourceCreateThumbnailWithTransform: true,
                        kCGImageSourceThumbnailMaxPixelSize: 512,
                      ] as CFDictionary),
                      let jpeg = UIImage(cgImage: image).jpegData(compressionQuality: 0.85) else { throw SocialFailure(code: "invalid_image") }
                return jpeg
            }.value
        } catch { if !Task.isCancelled { self.error = AureaText.t("social_error") } }
    }

    private func loadBanner() async {
        guard let item = selectedBanner else { return }
        busy = true; error = nil
        defer { busy = false }
        do {
            let gif = item.supportedContentTypes.contains { $0.conforms(to: .gif) }
            let url: URL?
            if gif { url = try await item.loadTransferable(type: ProfileGifFile.self)?.url }
            else { url = try await item.loadTransferable(type: SocialImageFile.self)?.url }
            guard let url else { throw SocialFailure(code: "invalid_image") }
            temporary.append(url)
            if Task.isCancelled { return }
            artAnimated = gif; art = url
        } catch { if !Task.isCancelled { self.error = AureaText.t("profile_banner_error") } }
    }

    private func save() {
        busy = true; error = nil
        Task {
            defer { busy = false }
            do {
                // Um envio que deu certo não se repete se o salvar falhar (username em uso, por exemplo).
                if let data = photo {
                    let file = FileManager.default.temporaryDirectory.appendingPathComponent("avatar-\(UUID().uuidString).jpg")
                    defer { try? FileManager.default.removeItem(at: file) }
                    try data.write(to: file, options: .atomic)
                    avatar = try await api.upload(file, kind: "avatar").id
                    photo = nil
                }
                if let file = art, file != sentArt {
                    let sent = try await api.uploadBanner(file)
                    banner = SocialBanner(id: sent.id, kind: sent.kind, name: sent.name, bytes: sent.bytes, animated: artAnimated)
                    sentArt = file
                }
                var body: [String: Any] = ["username": username, "name": name, "bio": bio]
                if let avatar { body["avatar"] = avatar } else { body["avatar"] = NSNull() }
                if profileMedia && banner?.id != profile.banner?.id {
                    if let banner { body["banner"] = banner.id } else { body["banner"] = NSNull() }
                }
                let account = try await api.call("/me", method: "PUT", body: body, as: SocialAccount.self)
                for file in temporary { try? FileManager.default.removeItem(at: file) }
                temporary = []
                saved(account.profile)
            } catch {
                switch (error as? SocialFailure)?.code {
                case "file_too_large", "invalid_image", "invalid_banner": self.error = AureaText.t("profile_banner_error")
                case "rate_limited": self.error = AureaText.t("app_community_limit")
                default: self.error = (error as? SocialFailure)?.message ?? AureaText.t("social_error")
                }
            }
        }
    }
}
