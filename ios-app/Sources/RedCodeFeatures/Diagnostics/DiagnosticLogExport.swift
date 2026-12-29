import Foundation
import SwiftUI
import RedCodeCore
#if canImport(UIKit)
import UIKit
#endif

/// 一次导出的结果：zip 路径与包含的日志文件数。
public struct DiagnosticLogExportResult: Equatable, Sendable {
    public let url: URL
    public let fileCount: Int
    public let bytes: Int
}

/// 「诊断日志」导出的窄接口：界面只依赖它，测试替换。
@MainActor
public protocol DiagnosticLogExporting: AnyObject {
    func export(days: Int) async throws -> DiagnosticLogExportResult
}

/// 生产实现：先把缓冲写完 → 现取通知授权状态写进 summary → 后台写出 zip 到临时目录（再经系统分享面板交给用户）。
@MainActor
public final class DiagnosticLogExportService: DiagnosticLogExporting {
    private let logs: DiagnosticLogs
    private let outputDirectory: URL
    private let clock: @Sendable () -> Date

    public init(
        logs: DiagnosticLogs,
        outputDirectory: URL = FileManager.default.temporaryDirectory.appendingPathComponent("diagnostic-logs", isDirectory: true),
        clock: @escaping @Sendable () -> Date = { Date() }
    ) {
        self.logs = logs
        self.outputDirectory = outputDirectory
        self.clock = clock
    }

    /// 生产默认的导出服务；文件日志未启用时为 nil（界面不显示入口）。
    public static func makeDefault() -> DiagnosticLogExportService? {
        DiagnosticLogs.current.map { DiagnosticLogExportService(logs: $0) }
    }

    public func export(days: Int) async throws -> DiagnosticLogExportResult {
        let count = LogExporter.clampDays(days)
        AppLog.info("log", "export start days=\(count)")
        await DiagnosticLogs.logNotificationSettings(reason: "export")
        await AppLog.flush()
        var info = logs.info
        info.appLanguage = info.appLanguage ?? RedCodeL10n.effectiveLanguage.rawValue
        let name = LogExporter.suggestedFileName(version: info.appVersion, buildNumber: info.buildNumber, now: clock())
        let directory = outputDirectory
        let target = directory.appendingPathComponent(name)
        let exporter = logs.exporter
        let exportInfo = info
        do {
            let selection = try await Task.detached(priority: .userInitiated) { () throws -> LogExportSelection in
                let fileManager = FileManager.default
                // 只保留本次导出：之前分享过的旧包不再留在临时目录里。
                try? fileManager.removeItem(at: directory)
                try fileManager.createDirectory(at: directory, withIntermediateDirectories: true)
                return try exporter.exportZip(days: count, info: exportInfo, to: target)
            }.value
            let bytes = (try? target.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
            AppLog.info("log", "export done days=\(count) files=\(selection.files.count) bytes=\(selection.totalBytes) zip_bytes=\(bytes)")
            return DiagnosticLogExportResult(url: target, fileCount: selection.files.count, bytes: bytes)
        } catch {
            AppLog.error("log", "export failed days=\(count)", error: error)
            throw error
        }
    }
}

// MARK: - 界面

/// 「关于 → 诊断日志」：天数 1–30（默认 7），导出 zip 后经系统分享面板（`UIActivityViewController`）发出。
struct V4DiagnosticLogsPage: View {
    let exporter: any DiagnosticLogExporting
    @State private var days = LogExporter.defaultDays
    @State private var isExporting = false
    @State private var errorMessage: String?
    @State private var shareItem: DiagnosticLogShareItem?
    @Environment(\.v4Theme) private var theme

    var body: some View {
        V4SettingsSubpage(RedCodeL10n.string("diagnostic_logs")) {
            VStack(spacing: 0) {
                V4Section(footer: RedCodeL10n.string("diagnostic_logs_privacy")) {
                    HStack(spacing: 12) {
                        Text(verbatim: RedCodeL10n.string("diagnostic_logs_days"))
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                        Spacer(minLength: 8)
                        Text(verbatim: RedCodeL10n.format("diagnostic_logs_days_value", days))
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.textSecondary)
                            .accessibilityIdentifier("diagnostic-logs-days-value")
                        Stepper("", value: $days, in: LogExporter.minDays...LogExporter.maxDays)
                            .labelsHidden()
                            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("diagnostic_logs_days")))
                            .accessibilityValue(Text(verbatim: RedCodeL10n.format("diagnostic_logs_days_value", days)))
                            .accessibilityIdentifier("diagnostic-logs-days")
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                }
                if let errorMessage {
                    V4AuthBanner(icon: "alert", message: errorMessage, identifier: "diagnostic-logs-error")
                        .padding(.horizontal, 16)
                        .padding(.bottom, 12)
                }
                V4Section {
                    V4SettingsRow(
                        RedCodeL10n.string(isExporting ? "diagnostic_logs_exporting" : "diagnostic_logs_export"),
                        tone: .accent,
                        centered: true
                    ) {
                        guard !isExporting else { return }
                        Task { await export() }
                    }
                    .accessibilityIdentifier("diagnostic-logs-export")
                }
            }
        }
        // 不在外层加 accessibilityIdentifier：会覆盖子控件的标识（关于页即如此），自动化按子控件标识定位。
        .sheet(item: $shareItem) { item in
            DiagnosticLogShareSheet(url: item.url)
                .accessibilityIdentifier("diagnostic-logs-share")
        }
    }

    private func export() async {
        isExporting = true
        errorMessage = nil
        defer { isExporting = false }
        do {
            let result = try await exporter.export(days: days)
            shareItem = DiagnosticLogShareItem(url: result.url)
        } catch {
            errorMessage = RedCodeL10n.string("diagnostic_logs_failed")
        }
    }
}

struct DiagnosticLogShareItem: Identifiable, Equatable {
    let url: URL
    var id: String { url.path }
}

#if canImport(UIKit)
/// 系统分享面板（存到“文件”、AirDrop、邮件、聊天 App 等）。
struct DiagnosticLogShareSheet: UIViewControllerRepresentable {
    let url: URL

    func makeUIViewController(context: Context) -> UIActivityViewController {
        let controller = UIActivityViewController(activityItems: [url], applicationActivities: nil)
        controller.completionWithItemsHandler = { activity, completed, _, error in
            let name = activity?.rawValue ?? "-"
            if let error {
                AppLog.warn("log", "share failed activity=\(name)", error: error)
            } else {
                AppLog.info("log", "share \(completed ? "completed" : "cancelled") activity=\(name)")
            }
        }
        return controller
    }

    func updateUIViewController(_ controller: UIActivityViewController, context: Context) {}
}
#else
struct DiagnosticLogShareSheet: View {
    let url: URL
    var body: some View { Text(verbatim: url.lastPathComponent) }
}
#endif
