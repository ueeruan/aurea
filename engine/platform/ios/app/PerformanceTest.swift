import SwiftUI
import UIKit
import Darwin

fileprivate enum DiagnosticLevel: String, Sendable {
    case balanced, intense

    var labelKey: String { "stress_level_" + rawValue }
}

fileprivate enum DiagnosticProbe: String, CaseIterable, Sendable {
    case render2D = "render_2d"
    case render3D = "render_3d"
    case motionBlur = "render_motion_blur"
    case exportVideo = "export_video"
    case memoryPressure = "memory_pressure"

    var labelKey: String {
        switch self {
        case .motionBlur: return "stress_probe_motion_blur"
        case .memoryPressure: return "stress_probe_memory"
        default: return "stress_probe_" + rawValue
        }
    }
}

fileprivate struct DiagnosticResult: Identifiable, Sendable {
    let probe: DiagnosticProbe
    let status: String
    let elapsedMs: Int?
    var id: DiagnosticProbe { probe }
}

private final class DiagnosticCancellation: @unchecked Sendable {
    private let lock = NSLock()
    private var cause: String?

    var reason: String? {
        lock.lock()
        defer { lock.unlock() }
        return cause
    }

    func request(_ reason: String) {
        lock.lock()
        defer { lock.unlock() }
        if cause == nil { cause = reason }
    }
}

private final class PerformanceReport {
    let url: URL
    let sessionID: String
    private let file: FileHandle

    private static var folder: URL {
        URL.applicationSupportDirectory.appendingPathComponent("PerformanceReports", isDirectory: true)
    }

    init(sessionID: String) throws {
        var directory = Self.folder
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var values = URLResourceValues()
        values.isExcludedFromBackup = true
        try directory.setResourceValues(values)
        self.sessionID = sessionID
        url = directory.appendingPathComponent("Aurea-\(Int(Date().timeIntervalSince1970))-\(sessionID).jsonl")
        try Data().write(to: url, options: .atomic)
        file = try FileHandle(forWritingTo: url)
        let old = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        for report in old.filter({ $0 != url && $0.pathExtension == "jsonl" && $0.lastPathComponent.hasPrefix("Aurea-") })
            .sorted(by: { $0.lastPathComponent > $1.lastPathComponent }).dropFirst(3) {
            try? FileManager.default.removeItem(at: report)
        }
    }

    func write(_ event: String, _ values: [String: Any] = [:]) throws {
        var row = values
        row["event"] = event
        row["schema"] = 1
        row["session_id"] = sessionID
        row["timestamp"] = ISO8601DateFormatter().string(from: Date())
        guard JSONSerialization.isValidJSONObject(row) else { throw CocoaError(.fileWriteUnknown) }
        var data = try JSONSerialization.data(withJSONObject: row, options: [.sortedKeys])
        data.append(10)
        try file.write(contentsOf: data)
        try file.synchronize()
    }

    func close() { try? file.close() }

    struct Snapshot: Sendable {
        let url: URL
        let status: String
        let results: [DiagnosticResult]
        let activeStage: String?
    }

    static func latest() -> Snapshot? {
        let oldFolder = AureaPaths.documents.appendingPathComponent("PerformanceReports", isDirectory: true)
        let urls = [folder, oldFolder].flatMap {
            (try? FileManager.default.contentsOfDirectory(at: $0, includingPropertiesForKeys: nil)) ?? []
        }.filter { $0.pathExtension == "jsonl" }
        return urls.sorted {
            // Both generations use Unix time; the older prefix included "iPhone".
            let lhs = $0.lastPathComponent.replacingOccurrences(of: "Aurea-iPhone-", with: "Aurea-")
            let rhs = $1.lastPathComponent.replacingOccurrences(of: "Aurea-iPhone-", with: "Aurea-")
            return lhs > rhs
        }.lazy.compactMap(read).first
    }

    static func read(_ url: URL) -> Snapshot? {
        guard let file = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? file.close() }
        guard let data = try? file.read(upToCount: 8 * 1024 * 1024) else { return nil }
        var started = false
        var status = "interrupted"
        var pending: DiagnosticProbe?
        var stage: String?
        var results: [DiagnosticResult] = []
        for line in data.split(separator: 10) {
            guard let row = (try? JSONSerialization.jsonObject(with: Data(line))) as? [String: Any],
                  let event = row["event"] as? String else { continue }
            let probe = (row["probe_id"] as? String).flatMap(DiagnosticProbe.init(rawValue:))
            switch event {
            case "session_start":
                started = true
            case "probe_start":
                pending = probe
                stage = row["stage"] as? String
            case "probe_stage":
                if let probe, pending == probe { stage = row["stage"] as? String ?? stage }
            case "probe_end":
                guard let probe else { continue }
                pending = nil
                stage = nil
                results.append(.init(probe: probe, status: row["status"] as? String ?? "failed",
                                     elapsedMs: row["elapsed_ms"] as? Int))
            case "session_end":
                status = row["status"] as? String ?? "completed"
            default:
                break
            }
        }
        guard started else { return nil }
        if let pending {
            results.append(.init(probe: pending, status: "interrupted", elapsedMs: nil))
        }
        return Snapshot(url: url, status: status, results: results, activeStage: status == "interrupted" ? stage : nil)
    }
}

@MainActor final class IPhonePerformanceTest: NSObject, ObservableObject {
    static let shared = IPhonePerformanceTest()
    @Published private(set) var running = false
    @Published private(set) var cancelling = false
    @Published fileprivate var current: DiagnosticProbe?
    @Published fileprivate var results: [DiagnosticResult] = []
    @Published private(set) var report: URL?
    @Published private(set) var status: String?
    @Published fileprivate var interruptedStage: String?
    private var cancellation: DiagnosticCancellation?
    private let worker = DispatchQueue(label: "aurea.diagnostic", qos: .userInitiated)

    override init() {
        super.init()
        worker.async { [weak self] in
            let snapshot = PerformanceReport.latest()
            DispatchQueue.main.async { [weak self] in
                guard let self, !self.running, self.report == nil else { return }
                self.restore(snapshot)
            }
        }
        NotificationCenter.default.addObserver(self, selector: #selector(backgrounded),
            name: UIApplication.didEnterBackgroundNotification, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(memoryWarning),
            name: UIApplication.didReceiveMemoryWarningNotification, object: nil)
    }

    fileprivate func start(_ level: DiagnosticLevel) {
        guard !running else { return }
        running = true
        cancelling = false
        status = nil
        interruptedStage = nil
        current = nil
        results = []
        let signal = DiagnosticCancellation()
        cancellation = signal
        let sessionID = UUID().uuidString.lowercased()
        var device = utsname()
        uname(&device)
        let machine = withUnsafeBytes(of: &device.machine) { bytes in
            String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
        }
        let osVersion = UIDevice.current.systemVersion
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? ""
        worker.async { [weak self] in
            let snapshot: PerformanceReport.Snapshot?
            do {
                let report = try PerformanceReport(sessionID: sessionID)
                defer { report.close() }
                try report.write("session_start", ["platform": "ios", "level": level.rawValue,
                    "device": machine, "os": osVersion, "version": version, "build": build,
                    "backend": "metal",
                    "physical_memory_bytes": ProcessInfo.processInfo.physicalMemory,
                    "low_power": ProcessInfo.processInfo.isLowPowerModeEnabled,
                    "thermal_state": ProcessInfo.processInfo.thermalState.rawValue])
                let temporary = FileManager.default.temporaryDirectory
                let prefix = "Aurea-Diagnostic-"
                let abandoned = (try? FileManager.default.contentsOfDirectory(at: temporary, includingPropertiesForKeys: nil)) ?? []
                for folder in abandoned where folder.lastPathComponent.hasPrefix(prefix) &&
                    UUID(uuidString: String(folder.lastPathComponent.dropFirst(prefix.count))) != nil {
                    try? FileManager.default.removeItem(at: folder)
                }
                let scratch = temporary.appendingPathComponent(prefix + sessionID, isDirectory: true)
                defer { try? FileManager.default.removeItem(at: scratch) }
                var count = 0
                var testStatus = "completed"
                do {
                    try FileManager.default.createDirectory(at: scratch, withIntermediateDirectories: true)
                    for probe in DiagnosticProbe.allCases {
                        guard signal.reason == nil else { break }
                        let began = ProcessInfo.processInfo.systemUptime
                        try report.write("probe_start", ["probe_id": probe.rawValue])
                        DispatchQueue.main.async { [weak self] in self?.current = probe }
                        var probeReport = autoreleasepool {
                            AureaRunDiagnosticProbe(probe.rawValue, level == .intense, scratch.path,
                                { signal.reason != nil }, { stage, metrics in
                                    do { try report.write("probe_stage", ["probe_id": probe.rawValue,
                                                                         "stage": stage, "metrics": metrics]) }
                                    catch { signal.request("checkpoint_io") }
                                })
                        }
                        if let stopReason = probeReport["stop_reason"] as? String { signal.request(stopReason) }
                        let elapsed = Int((ProcessInfo.processInfo.systemUptime - began) * 1_000)
                        let probeStatus = probeReport["status"] as? String ?? "failed"
                        probeReport["probe_id"] = probe.rawValue
                        probeReport["elapsed_ms"] = elapsed
                        try report.write("probe_end", probeReport)
                        count += 1
                        let result = DiagnosticResult(probe: probe, status: probeStatus, elapsedMs: elapsed)
                        DispatchQueue.main.async { [weak self] in self?.results.append(result) }
                    }
                    if signal.reason == "user" { testStatus = "cancelled" }
                    else if signal.reason != nil { testStatus = "interrupted" }
                    try report.write("session_end", ["status": testStatus, "probes_finished": count,
                        "reason": signal.reason ?? "finished"])
                } catch {
                    try? report.write("session_end", ["status": "failed", "reason": "checkpoint_io"])
                }
                snapshot = PerformanceReport.read(report.url)
            } catch {
                snapshot = nil
            }
            DispatchQueue.main.async { [weak self] in self?.finish(snapshot) }
        }
    }

    func stop() { requestCancellation("user") }

    private func requestCancellation(_ reason: String) {
        guard running else { return }
        cancellation?.request(reason)
        cancelling = true
    }

    @objc private func backgrounded() { requestCancellation("background") }
    @objc private func memoryWarning() { requestCancellation("memory_warning") }

    private func finish(_ snapshot: PerformanceReport.Snapshot?) {
        running = false
        cancelling = false
        current = nil
        cancellation = nil
        if let snapshot { restore(snapshot) }
        else { status = "failed" }
    }

    private func restore(_ snapshot: PerformanceReport.Snapshot?) {
        guard let snapshot else { return }
        report = snapshot.url
        status = snapshot.status
        results = snapshot.results
        interruptedStage = snapshot.activeStage
    }
}

struct PerformanceTestPanel: View {
    @EnvironmentObject private var model: AureaModel
    @Environment(\.dismiss) private var dismiss
    @ObservedObject private var test = IPhonePerformanceTest.shared
    @State private var projectExportReport: ExportEvidence?

    private struct ExportEvidence {
        let text: String
        let summary: String
    }

    var body: some View {
        NavigationStack {
            Form {
                if let evidence = projectExportReport {
                    Section {
                        DisclosureGroup(AureaText.t("stress_last_export_report")) {
                            VStack(alignment: .leading, spacing: 8) {
                                if !evidence.summary.isEmpty { Text(verbatim: evidence.summary) }
                                Text(verbatim: evidence.text)
                            }
                            .font(.system(.caption, design: .monospaced))
                            .textSelection(.enabled)
                        }
                        .accessibilityIdentifier("performance.details.projectExport")
                        Text(AureaText.t("stress_last_export_hint")).font(.caption)
                        ShareLink(item: evidence.text) {
                            Label(AureaText.t("stress_compartilhar"), systemImage: "square.and.arrow.up")
                        }
                        .disabled(test.running)
                        .accessibilityIdentifier("performance.share.projectExport")
                    }
                }
                Section {
                    Text(AureaText.t("stress_corpo"))
                    if test.running {
                        ProgressView(value: Double(test.results.count), total: Double(DiagnosticProbe.allCases.count))
                        if let probe = test.current { Text(AureaText.t(probe.labelKey)) }
                        Button(AureaText.t(test.cancelling ? "stress_cancelling" : "stress_cancel"), role: .destructive) {
                            test.stop()
                        }
                        .disabled(test.cancelling)
                    } else {
                        startButton(.balanced)
                        startButton(.intense)
                    }
                }
                Section(AureaText.t("stress_last_report")) {
                    if let status = test.status { Text(AureaText.t("stress_status_" + status)) }
                    if let stage = test.interruptedStage { Text(verbatim: "stage=\(stage)").font(.caption.monospaced()) }
                    ForEach(test.results) { result in
                        LabeledContent {
                            VStack(alignment: .trailing) {
                                Text(AureaText.t("stress_status_" + result.status))
                                if let elapsed = result.elapsedMs {
                                    Text("\(elapsed.formatted()) ms").font(.caption).monospacedDigit()
                                }
                            }
                        } label: {
                            Text(AureaText.t(result.probe.labelKey))
                        }
                    }
                    if let report = test.report, !test.running {
                        ShareLink(item: report) {
                            Label(AureaText.t("perf_share_last"), systemImage: "square.and.arrow.up")
                        }
                    }
                }
            }
            .navigationTitle(AureaText.t("stress_titulo"))
            .task { projectExportReport = Self.exportReportForSharing() }
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button(AureaText.t("common_close")) { dismiss() }
                }
            }
        }
    }

    private static func exportReportForSharing() -> ExportEvidence? {
        let prefix = "[export-diagnostic] "
        let diagnostic = ProblemReport.stepsWithExportDiagnostics("")
        guard diagnostic.hasPrefix(prefix),
              var report = (try? JSONSerialization.jsonObject(with: Data(diagnostic.dropFirst(prefix.count).utf8))) as? [String: Any],
              (report["schema"] as? NSNumber)?.intValue == 1,
              let attempts = report["attempts"] as? [[String: Any]] else { return nil }
        // Encoder narratives can carry raw backend error text.
        report["attempts"] = attempts.map { $0.filter { $0.key != "encoderPath" } }
        guard let text = try? JSONSerialization.data(withJSONObject: report, options: [.sortedKeys, .prettyPrinted]) else { return nil }
        let last = attempts.last ?? [:]
        let endedFrom = last["endedFrom"] as? String ?? ""
        let stage = endedFrom.isEmpty ? (last["sessionStage"] as? String ?? "") : endedFrom
        var fields = stage.isEmpty ? [] : ["stage=\(stage)"]
        if (last["hasResult"] as? Bool) != false, let result = last["result"] as? Int { fields.append("result=\(result)") }
        return ExportEvidence(text: String(decoding: text, as: UTF8.self), summary: fields.joined(separator: " · "))
    }

    private func startButton(_ level: DiagnosticLevel) -> some View {
        Button(AureaText.t(level.labelKey)) { test.start(level) }
            .disabled(model.importingMedia || model.showExport)
            .accessibilityIdentifier("performance.start." + level.rawValue)
    }
}

struct PerformanceTestBadge: View {
    @ObservedObject private var test = IPhonePerformanceTest.shared
    @State private var details = false

    var body: some View {
        if test.running {
            HStack {
                Button(AureaText.t("stress_titulo")) { details = true }
                Button(AureaText.t("stress_cancel")) { test.stop() }.disabled(test.cancelling)
            }
            .font(.caption.bold()).padding(10).background(.ultraThinMaterial, in: Capsule())
            .sheet(isPresented: $details) { PerformanceTestPanel() }
        }
    }
}
