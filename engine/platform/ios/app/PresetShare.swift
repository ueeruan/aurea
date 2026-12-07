// =============================================================================
//  Aurea / platform / ios / app / PresetShare.swift
//
//  1.1.5 — presets por QR (par do `presets/PresetShare.kt` + `PresetQr.kt` do
//  Android). O preset da pessoa vai para o Worker (`discovery/preset_share.js`),
//  que devolve um id curto e o link público `<origem>/p/<id>`; o QR leva esse
//  link. Quem lê no Aurea (câmera, imagem da galeria ou link colado) baixa o
//  preset e ele entra em "Meus presets" depois de confirmar. Só o JSON do
//  preset viaja: nada do projeto nem de mídia.
// =============================================================================
import SwiftUI
import AVFoundation
import CoreImage
import CoreImage.CIFilterBuiltins
import PhotosUI

// MARK: - Link

enum PresetShareLink {
    /// O Worker (o endereço fixo do app) e o domínio do site, quando a rota /p/ estiver ligada lá.
    static let hosts: Set<String> = ["aurea-ai-discovery.aureaapp.workers.dev", "aureaeditor.com", "www.aureaeditor.com"]
    /// O alfabeto do id (sem 0/o, 1/l/i), igual ao `PRESET_SHARE_ID` do Worker.
    private static let alphabet = Set("23456789abcdefghjkmnpqrstuvwxyz")

    static func isId(_ text: String) -> Bool { text.count == 10 && text.allSatisfy { alphabet.contains($0) } }

    /// O id em `aurea://preset/<id>`, `https://<host conhecido>/p/<id>` ou — com
    /// `allowBareId` — o código de 10 símbolos sozinho. O resto = nil.
    static func id(from text: String?, allowBareId: Bool = true) -> String? {
        guard let raw = text?.trimmingCharacters(in: .whitespacesAndNewlines), !raw.isEmpty, raw.count <= 512 else { return nil }
        if allowBareId, isId(raw.lowercased()) { return raw.lowercased() }
        guard let parts = URLComponents(string: raw) else { return nil }
        var candidate: String?
        switch parts.scheme?.lowercased() {
        case "aurea":
            if parts.host?.lowercased() == "preset" { candidate = parts.path.trimmingCharacters(in: CharacterSet(charactersIn: "/")) }
        case "https":
            if let host = parts.host?.lowercased(), hosts.contains(host), parts.user == nil, parts.path.hasPrefix("/p/") {
                var rest = String(parts.path.dropFirst(3))
                while rest.hasSuffix("/") { rest.removeLast() }
                candidate = rest
            }
        default: break
        }
        guard let id = candidate?.lowercased(), isId(id) else { return nil }
        return id
    }
}

// MARK: - Worker

struct PresetShareFailure: Error { let code: String }

struct SharedPreset {
    let id: String
    let kind: String
    let name: String
    let json: String
}

enum PresetShareAPI {
    /// Igual ao `PRESET_SHARE_MAX_BYTES` do Worker.
    static let maxPresetBytes = 256 * 1024
    private static let kinds: Set<String> = ["effects", "text", "animation", "caption", "curve"]

    /// O preset que dá para compartilhar (o formato do motor, um dos cinco tipos).
    static func shareable(_ json: String?) -> Bool {
        guard let json, json.utf8.count <= maxPresetBytes, let data = json.data(using: .utf8),
              let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any] else { return false }
        return (object["aurea_preset"] as? NSNumber)?.intValue == 1 && kinds.contains(object["kind"] as? String ?? "")
    }

    /// Publica (ou acha o mesmo já publicado pela conta) e devolve o id e o link.
    static func publish(token: String, json: String) async throws -> (id: String, url: String) {
        guard let url = URL(string: ContaAPI.base + "/api/presets/share") else { throw PresetShareFailure(code: "network") }
        var request = URLRequest(url: url, timeoutInterval: 30)
        request.httpMethod = "POST"
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        request.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization")
        request.httpBody = Data(json.utf8)
        let object = try await send(request)
        guard let id = object["id"] as? String, PresetShareLink.isId(id),
              let link = object["url"] as? String, link.hasPrefix("https://") else { throw PresetShareFailure(code: "invalid_response") }
        return (id, link)
    }

    /// Baixa o preset do id.
    static func fetch(_ id: String) async throws -> SharedPreset {
        guard let clean = PresetShareLink.id(from: id),
              let url = URL(string: ContaAPI.base + "/api/presets/share/\(clean)") else { throw PresetShareFailure(code: "not_found") }
        var request = URLRequest(url: url, timeoutInterval: 30)
        request.setValue("application/json", forHTTPHeaderField: "Accept")
        let object = try await send(request)
        guard let preset = object["preset"] as? [String: Any],
              let data = try? JSONSerialization.data(withJSONObject: preset),
              let json = String(data: data, encoding: .utf8), shareable(json) else { throw PresetShareFailure(code: "invalid_preset") }
        let name = (object["name"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? (preset["name"] as? String ?? "")
        return SharedPreset(id: clean, kind: preset["kind"] as? String ?? "", name: name, json: json)
    }

    private static func send(_ request: URLRequest) async throws -> [String: Any] {
        let data: Data
        let response: URLResponse
        do { (data, response) = try await ContaAPI.session.data(for: request) }
        catch { throw PresetShareFailure(code: "network") }
        guard data.count <= 300 * 1024 else { throw PresetShareFailure(code: "invalid_response") }
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        guard (200..<300).contains(status) else {
            throw PresetShareFailure(code: (object?["error"] as? String).flatMap { $0.isEmpty ? nil : $0 } ?? "http_\(status)")
        }
        guard let object else { throw PresetShareFailure(code: "invalid_response") }
        return object
    }
}

// MARK: - Estado

/// O que qualquer tela pede (par do `PresetQr` do Android): mostrar o QR de um
/// preset da pessoa, abrir o leitor e o link de fora. `PresetQrHost` (raiz) desenha.
@MainActor
final class PresetQrCenter: ObservableObject {
    static let shared = PresetQrCenter()
    /// O preset da pessoa cujo QR está na tela.
    @Published var sharing: PanelPresetEntry?
    /// A folha "Ler QR de preset" está aberta.
    @Published var receiving = false
    /// Id lido/recebido: baixar e perguntar se entra em "Meus presets".
    @Published var pendingId: String?
    /// Sobe a cada preset adicionado (as listas de presets releem).
    @Published private(set) var addedCount = 0

    /// AureaApp: `aurea://preset/<id>` ou o link `/p/<id>` (um código solto não é link).
    @discardableResult func openLink(_ url: URL) -> Bool {
        guard let id = PresetShareLink.id(from: url.absoluteString, allowBareId: false) else { return false }
        sharing = nil
        receiving = false
        pendingId = id
        return true
    }

    /// Grava em "Meus presets" sem sobrescrever um de mesmo nome. Devolve o nome final.
    func save(_ preset: SharedPreset) -> String? {
        let kinds: [String: PanelPresetKind] = ["effects": .effects, "text": .text, "animation": .animation, "caption": .caption, "curve": .curve]
        guard let kind = kinds[preset.kind] else { return nil }
        let base = preset.name.isEmpty ? AureaText.t("panel_presets") : preset.name
        do {
            try FileManager.default.createDirectory(at: kind.directory, withIntermediateDirectories: true)
            var name = base, index = 2
            while FileManager.default.fileExists(atPath: kind.directory.appendingPathComponent(PanelPresetKind.fileName(name)).path) {
                name = "\(base) (\(index))"; index += 1
            }
            let fileName = PanelPresetKind.fileName(name)
            guard fileName != ".json" else { return nil }
            try preset.json.write(to: kind.directory.appendingPathComponent(fileName), atomically: true, encoding: .utf8)
            addedCount += 1
            return name
        } catch { return nil }
    }

    /// O QR nítido (CIQRCodeGenerator, módulos ampliados sem suavizar).
    static func qrImage(_ text: String) -> UIImage? {
        let filter = CIFilter.qrCodeGenerator()
        filter.message = Data(text.utf8)
        filter.correctionLevel = "M"
        guard let output = filter.outputImage else { return nil }
        let scaled = output.transformed(by: CGAffineTransform(scaleX: 12, y: 12))
        guard let image = CIContext().createCGImage(scaled, from: scaled.extent) else { return nil }
        return UIImage(cgImage: image)
    }

    /// O texto do QR numa imagem (um print do QR que chegou no mensageiro).
    static func decodeQr(_ data: Data) -> String? {
        guard let image = CIImage(data: data) else { return nil }
        let detector = CIDetector(ofType: CIDetectorTypeQRCode, context: nil, options: [CIDetectorAccuracy: CIDetectorAccuracyHigh])
        let found = detector?.features(in: image).compactMap { ($0 as? CIQRCodeFeature)?.messageString } ?? []
        return found.first { PresetShareLink.id(from: $0) != nil } ?? found.first
    }
}

// MARK: - Raiz

/// As folhas e o aviso dos presets por QR (ContentView: Home e editor).
struct PresetQrHost: View {
    @EnvironmentObject private var model: AureaModel
    @ObservedObject private var center = PresetQrCenter.shared

    var body: some View {
        ZStack {
            Color.clear.frame(width: 0, height: 0)
                .sheet(item: $center.sharing) { entry in
                    PresetShareSheet(entry: entry).environmentObject(model).presentationDetents([.medium, .large])
                }
            Color.clear.frame(width: 0, height: 0)
                .sheet(isPresented: $center.receiving) {
                    PresetReceiveSheet { id in
                        center.receiving = false
                        center.pendingId = id
                    }.environmentObject(model).presentationDetents([.large])
                }
            if let id = center.pendingId {
                PresetImportDialog(id: id) { center.pendingId = nil }.id(id)
            }
        }
    }
}

// MARK: - Mostrar o QR

private struct PresetShareSheet: View {
    @EnvironmentObject private var model: AureaModel
    let entry: PanelPresetEntry
    @State private var result: (id: String, url: String)?
    @State private var copied = false   // o toast sairia atrás da folha
    @State private var failure: String?

    var body: some View {
        AureaModalSheet {
            VStack(spacing: 12) {
                Text(AureaText.t("pqr_share_title")).font(.aurea(size: 17, weight: .bold)).foregroundStyle(AureaColors.text)
                    .accessibilityAddTraits(.isHeader)
                Text(entry.name).font(.aurea(size: 14)).foregroundStyle(AureaColors.muted).lineLimit(1)
                if let result {
                    if let image = PresetQrCenter.qrImage(result.url) {
                        Image(uiImage: image).interpolation(.none).resizable().scaledToFit()
                            .padding(14).background(Color.white, in: RoundedRectangle(cornerRadius: 12))
                            .frame(width: 248, height: 248)
                            .accessibilityLabel(AureaText.t("pqr_qr_a11y", entry.name))
                            .accessibilityIdentifier("presetQr.code")
                    }
                    Text(result.url).font(.aurea(size: 12)).foregroundStyle(AureaColors.muted)
                        .multilineTextAlignment(.center).lineLimit(2).textSelection(.enabled)
                    HStack(spacing: 10) {
                        QrPillButton(glyph: CupertinoGlyph.DocOnDoc, label: AureaText.t(copied ? "pqr_link_copied" : "pqr_copy_link"), tag: "presetQr.copy") {
                            UIPasteboard.general.string = result.url
                            copied = true
                        }
                        if let url = URL(string: result.url) {
                            ShareLink(item: url) {
                                QrPillLabel(glyph: CupertinoGlyph.SquareArrowUp, label: AureaText.t("pqr_share_link"), enabled: true)
                            }.accessibilityLabel(AureaText.t("pqr_share_link")).accessibilityIdentifier("presetQr.send")
                        }
                    }
                    Text(AureaText.t("pqr_share_hint")).font(.aurea(size: 12.5)).foregroundStyle(AureaColors.muted)
                        .multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true)
                } else if let failure {
                    Text(failure).font(.aurea(size: 14)).foregroundStyle(AureaColors.text)
                        .multilineTextAlignment(.center).padding(.vertical, 24)
                } else {
                    Text(AureaText.t("pqr_uploading")).font(.aurea(size: 14)).foregroundStyle(AureaColors.muted).padding(.vertical, 40)
                }
            }
            .padding(.horizontal, 20).padding(.bottom, 20)
            .frame(maxWidth: .infinity)
            .accessibilityIdentifier("presetQr.share")
        }
        .task(id: entry.id) { await publish() }
    }

    private func publish() async {
        guard let json = entry.source, PresetShareAPI.shareable(json) else { failure = AureaText.t("pqr_invalid"); return }
        guard let session = ContaModel.lerSessao() else { failure = AureaText.t("pqr_login_needed"); return }
        do { result = try await PresetShareAPI.publish(token: session.token, json: json) }
        catch {
            switch (error as? PresetShareFailure)?.code {
            case "rate_limited", "share_quota": failure = AureaText.t("pqr_too_many")
            case "unauthorized": failure = AureaText.t("pqr_login_needed")
            case "invalid_preset", "preset_too_large": failure = AureaText.t("pqr_invalid")
            default: failure = AureaText.t("pqr_error")
            }
        }
    }
}

// MARK: - Ler o QR

private struct PresetReceiveSheet: View {
    @EnvironmentObject private var model: AureaModel
    let onId: (String) -> Void
    @State private var typed = ""
    @State private var picked: PhotosPickerItem?
    @State private var cameraState: AVAuthorizationStatus = AVCaptureDevice.authorizationStatus(for: .video)
    @State private var notPreset = false   // o aviso fica dentro da folha: um toast sairia atrás dela

    var body: some View {
        AureaModalSheet {
            ScrollView {
                VStack(spacing: 12) {
                    Text(AureaText.t("pqr_scan_title")).font(.aurea(size: 17, weight: .bold)).foregroundStyle(AureaColors.text)
                        .accessibilityAddTraits(.isHeader)
                    Text(AureaText.t("pqr_scan_hint")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted).multilineTextAlignment(.center)
                    ZStack {
                        Color.black
                        if cameraState == .authorized {
                            PresetQrScanner { accept($0) }
                        } else if cameraState == .denied || cameraState == .restricted {
                            Text(AureaText.t("pqr_camera_denied")).font(.aurea(size: 13)).foregroundStyle(AureaColors.muted)
                                .multilineTextAlignment(.center).padding(16)
                        }
                    }
                    .aspectRatio(1, contentMode: .fit).frame(maxHeight: 320)
                    .clipShape(RoundedRectangle(cornerRadius: 16))
                    .accessibilityIdentifier("presetQr.camera")
                    PhotosPicker(selection: $picked, matching: .images) {
                        QrPillLabel(glyph: CupertinoGlyph.Photo, label: AureaText.t("pqr_from_image"), enabled: true)
                    }.accessibilityLabel(AureaText.t("pqr_from_image")).accessibilityIdentifier("presetQr.image")
                    HStack(spacing: 8) {
                        TextField("", text: $typed, prompt: Text(AureaText.t("pqr_paste_hint")).foregroundColor(AureaColors.muted))
                            .font(.aurea(size: 13.5)).textFieldStyle(.plain).tint(AureaColors.accent)
                            .autocorrectionDisabled().textInputAutocapitalization(.never)
                            .padding(.horizontal, 12).frame(height: 44)
                            .background(AureaColors.chip, in: RoundedRectangle(cornerRadius: 10))
                            .accessibilityLabel(AureaText.t("pqr_paste_hint"))
                            .accessibilityIdentifier("presetQr.paste")
                            .onSubmit { accept(typed) }
                        QrPillButton(glyph: nil, label: AureaText.t("pqr_open"), tag: "presetQr.open",
                                     enabled: !typed.trimmingCharacters(in: .whitespaces).isEmpty) { accept(typed) }
                    }
                    if notPreset {
                        Text(AureaText.t("pqr_not_preset")).font(.aurea(size: 13)).foregroundStyle(AureaColors.lightDanger)
                            .multilineTextAlignment(.center).accessibilityIdentifier("presetQr.warning")
                    }
                }
                .padding(.horizontal, 20).padding(.bottom, 20)
            }
            .accessibilityIdentifier("presetQr.scan")
        }
        .onAppear {
            guard cameraState == .notDetermined else { return }
            AVCaptureDevice.requestAccess(for: .video) { _ in
                DispatchQueue.main.async { cameraState = AVCaptureDevice.authorizationStatus(for: .video) }
            }
        }
        .onChange(of: typed) { _ in notPreset = false }
        .onChange(of: picked) { item in
            guard let item else { return }
            Task {
                let data = try? await item.loadTransferable(type: Data.self)
                picked = nil
                guard let data, let text = PresetQrCenter.decodeQr(data) else { warn(); return }
                accept(text)
            }
        }
    }

    private func accept(_ text: String) {
        if let id = PresetShareLink.id(from: text) { notPreset = false; onId(id) } else { warn() }
    }

    private func warn() {
        guard !notPreset else { return }
        notPreset = true
        UIAccessibility.post(notification: .announcement, argument: AureaText.t("pqr_not_preset"))
    }
}

/// A prévia da câmera de trás lendo QR (AVCaptureMetadataOutput, `.qr`).
private struct PresetQrScanner: UIViewRepresentable {
    let onCode: (String) -> Void
    func makeUIView(context: Context) -> PresetQrScannerView {
        let view = PresetQrScannerView()
        view.onCode = onCode
        view.start()
        return view
    }
    func updateUIView(_ view: PresetQrScannerView, context: Context) { view.onCode = onCode }
    static func dismantleUIView(_ view: PresetQrScannerView, coordinator: ()) { view.stop() }
}

final class PresetQrScannerView: UIView, AVCaptureMetadataOutputObjectsDelegate {
    var onCode: ((String) -> Void)?
    private let session = AVCaptureSession()
    private var last: String?
    override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
    private var previewLayer: AVCaptureVideoPreviewLayer? { layer as? AVCaptureVideoPreviewLayer }

    func start() {
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: .back),
              let input = try? AVCaptureDeviceInput(device: device) else { return }
        session.beginConfiguration()
        guard session.canAddInput(input) else { session.commitConfiguration(); return }
        session.addInput(input)
        let output = AVCaptureMetadataOutput()
        guard session.canAddOutput(output) else { session.commitConfiguration(); return }
        session.addOutput(output)
        output.setMetadataObjectsDelegate(self, queue: .main)
        if output.availableMetadataObjectTypes.contains(.qr) { output.metadataObjectTypes = [.qr] }
        session.commitConfiguration()
        previewLayer?.session = session
        previewLayer?.videoGravity = .resizeAspectFill
        let running = session
        DispatchQueue.global(qos: .userInitiated).async { running.startRunning() }
    }

    func stop() {
        let running = session
        DispatchQueue.global(qos: .userInitiated).async { if running.isRunning { running.stopRunning() } }
    }

    func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput metadataObjects: [AVMetadataObject],
                        from connection: AVCaptureConnection) {
        guard let text = (metadataObjects.first as? AVMetadataMachineReadableCodeObject)?.stringValue, text != last else { return }
        last = text
        onCode?(text)
    }
}

// MARK: - Adicionar

private struct PresetImportDialog: View {
    @EnvironmentObject private var model: AureaModel
    let id: String
    let onDone: () -> Void
    @State private var preset: SharedPreset?
    @State private var failure: String?

    var body: some View {
        Group {
            if let preset {
                let name = preset.name.isEmpty ? AureaText.t("panel_presets") : preset.name
                AureaAlert(title: AureaText.t("pqr_add_title"),
                           message: AureaText.t("pqr_add_message", name, kindLabel(preset.kind)),
                           confirmLabel: AureaText.t("pqr_add_confirm"),
                           onConfirm: {
                               if let saved = PresetQrCenter.shared.save(preset) { model.toast = AureaText.t("pqr_added", saved) }
                               else { model.toast = AureaText.t("pqr_invalid") }
                           },
                           onDismiss: onDone)
            } else if let failure {
                AureaAlert(title: failure, showCancel: false, onConfirm: {}, onDismiss: onDone)
            } else {
                AureaAlert(title: AureaText.t("pqr_loading"), confirmLabel: AureaText.t("common_cancel"), showCancel: false,
                           onConfirm: {}, onDismiss: onDone)
            }
        }
        .task(id: id) {
            do { preset = try await PresetShareAPI.fetch(id) }
            catch {
                switch (error as? PresetShareFailure)?.code {
                case "not_found": failure = AureaText.t("pqr_not_found")
                case "invalid_preset": failure = AureaText.t("pqr_invalid")
                case "rate_limited": failure = AureaText.t("pqr_too_many")
                default: failure = AureaText.t("pqr_fetch_error")
                }
            }
        }
    }

    private func kindLabel(_ kind: String) -> String {
        let kinds: [String: PanelPresetKind] = ["effects": .effects, "text": .text, "animation": .animation, "caption": .caption, "curve": .curve]
        return kinds[kind]?.label ?? kind
    }
}

// MARK: - Botões

private struct QrPillLabel: View {
    let glyph: Character?
    let label: String
    let enabled: Bool
    var body: some View {
        HStack(spacing: 8) {
            if let glyph { CupertinoGlyph.text(glyph, size: 17, color: enabled ? AureaColors.accent : AureaColors.muted) }
            Text(label).font(.aurea(size: 13.5, weight: .semibold)).lineLimit(1)
                .foregroundStyle(enabled ? AureaColors.accent : AureaColors.muted)
        }
        .padding(.horizontal, 14).frame(height: 44)
        .background(enabled ? AureaColors.accentDim : AureaColors.chip, in: RoundedRectangle(cornerRadius: 12))
        .contentShape(Rectangle())
    }
}

private struct QrPillButton: View {
    let glyph: Character?
    let label: String
    let tag: String
    var enabled = true
    let action: () -> Void
    var body: some View {
        Button(action: action) { QrPillLabel(glyph: glyph, label: label, enabled: enabled) }
            .buttonStyle(AureaPressStyle()).disabled(!enabled)
            .accessibilityLabel(label).accessibilityIdentifier(tag)
    }
}
