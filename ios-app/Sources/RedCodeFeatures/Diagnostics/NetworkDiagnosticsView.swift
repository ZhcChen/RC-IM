import SwiftUI
import RedCodeNetworking
#if canImport(UIKit)
import UIKit
#endif

/// 网络诊断页（v4 外观，原型 `settings/network`，011 T031 收尾）：状态头 + 三项检测（API 地址 / 实时连接 / 服务器连通性）
/// + 最近请求 + “复制诊断信息 / 重新检测”。登录页以 sheet 呈现、设置页以导航子页呈现，二者共用本视图；
/// 行为（进入即读取记录、同一时刻只检测一次、复制诊断文本）沿用 `NetworkDiagnosticsController`。
public struct NetworkDiagnosticsView: View {
    @StateObject private var controller: NetworkDiagnosticsController
    private let backLabel: String
    @Environment(\.dismiss) private var dismiss

    public init(context: NetworkDiagnosticsContext, backLabel: String) {
        self.backLabel = backLabel
        _controller = StateObject(
            wrappedValue: NetworkDiagnosticsController(context: context, copyToPasteboard: Self.copyToPasteboard)
        )
    }

    private static func copyToPasteboard(_ text: String) {
        #if canImport(UIKit)
        UIPasteboard.general.string = text
        #endif
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("network_diagnostics"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4NetworkDiagnosticsContent(
                apiAddress: controller.apiAddress,
                webSocketStatus: controller.webSocketStatus,
                probeState: controller.probeState,
                records: controller.displayRecords,
                copied: controller.copied,
                onRecheck: { Task { await controller.recheck() } },
                onCopy: { controller.copyReport() }
            )
        }
        .task { controller.refresh() }
        .accessibilityIdentifier("network-diagnostics-screen")
    }
}

/// 网络诊断显示部件（无控制器，快照测试直接渲染）。
struct V4NetworkDiagnosticsContent: View {
    let apiAddress: String
    let webSocketStatus: WebSocketConnectionStatus?
    let probeState: NetworkProbeState
    let records: [NetworkRequestRecord]
    let copied: Bool
    let onRecheck: () -> Void
    let onCopy: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            head
            V4Section {
                V4StatusRow(
                    icon: "server",
                    title: RedCodeL10n.string("mine_netdiag_api_address"),
                    value: apiAddress,
                    identifier: "network-diagnostics-api"
                )
                V4StatusRow(
                    icon: "chats",
                    title: RedCodeL10n.string("mine_netdiag_ws_status"),
                    value: webSocketLabel,
                    state: webSocketState,
                    separator: true,
                    identifier: "network-diagnostics-ws"
                )
                V4StatusRow(
                    icon: "globe",
                    title: RedCodeL10n.string("mine_netdiag_connectivity"),
                    value: probeLabel,
                    valueTone: probeTone,
                    state: probeRowState,
                    separator: true,
                    identifier: "network-diagnostics-probe"
                )
            }
            V4Section(RedCodeL10n.string("mine_netdiag_recent")) {
                if records.isEmpty {
                    Text(verbatim: RedCodeL10n.string("mine_netdiag_empty"))
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(14)
                } else {
                    VStack(alignment: .leading, spacing: 10) {
                        ForEach(Array(records.enumerated()), id: \.offset) { _, record in
                            VStack(alignment: .leading, spacing: 2) {
                                Text(verbatim: NetworkDiagnosticsReport.describe(record))
                                    .font(.system(size: theme.fontScale.scaled(11), design: .monospaced))
                                    .foregroundColor(record.succeeded ? theme.colors.text : theme.colors.danger)
                                    .fixedSize(horizontal: false, vertical: true)
                                Text(verbatim: Self.timeFormatter.string(from: record.time))
                                    .font(theme.font(.xs))
                                    .foregroundColor(theme.colors.textSecondary)
                            }
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(14)
                    .accessibilityIdentifier("network-diagnostics-report")
                }
            }
            V4ButtonStack {
                V4WideButton(
                    title: RedCodeL10n.string(copied ? "network_diagnostics_copied" : "network_diagnostics_copy"),
                    icon: copied ? "check" : "copy",
                    identifier: "network-diagnostics-copy",
                    action: onCopy
                )
                V4WideButton(
                    title: RedCodeL10n.string(isRunning ? "mine_netdiag_rechecking" : "mine_netdiag_recheck"),
                    icon: "refresh",
                    kind: .ghost,
                    busy: isRunning,
                    identifier: "network-diagnostics-recheck",
                    action: onRecheck
                )
                .disabled(isRunning)
            }
            Text(verbatim: RedCodeL10n.string("network_diagnostics_intro"))
                .font(theme.font(.xs))
                .foregroundColor(theme.colors.textSecondary)
                .multilineTextAlignment(.center)
                .lineSpacing(3)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.horizontal, 32)
                .padding(.bottom, 14)
        }
    }

    /// 状态头（原型 `.st-diag-head`）：未检测 = Wi-Fi 图标；检测中 = 转圈；通过 = 绿色对勾；失败 = 红色提示。
    private var head: some View {
        VStack(spacing: 8) {
            ZStack {
                Circle().fill(headTint.opacity(0.14))
                if isRunning {
                    V4Spinner(size: 34)
                } else {
                    V4Icon(headIcon, points: 36).foregroundColor(headTint)
                }
            }
            .frame(width: 76, height: 76)
            Text(verbatim: headTitle)
                .font(theme.font(.lg, weight: .bold))
                .foregroundColor(theme.colors.text)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
        }
        .frame(maxWidth: .infinity)
        .padding(EdgeInsets(top: 14, leading: 32, bottom: 12, trailing: 32))
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("network-diagnostics-head")
    }

    private var isRunning: Bool { probeState == .running }

    private var probeResult: ConnectivityProbeResult? {
        if case .finished(let result) = probeState { return result }
        return nil
    }

    private var headIcon: String {
        guard let result = probeResult else { return "wifi" }
        return result.reachable ? "check" : "alert"
    }

    private var headTint: Color {
        guard let result = probeResult else { return theme.accent.accent }
        return result.reachable ? theme.colors.online : theme.colors.danger
    }

    private var headTitle: String {
        probeResult == nil && !isRunning ? RedCodeL10n.string("network_diagnostics") : probeLabel
    }

    private var webSocketLabel: String {
        guard let status = webSocketStatus else { return RedCodeL10n.string("mine_netdiag_ws_not_connected") }
        return RedCodeL10n.string("mine_netdiag_ws_\(status.rawValue)")
    }

    private var webSocketState: V4StatusRow.State {
        switch webSocketStatus {
        case .authenticated?, .connected?: .ok
        case .connecting?: .running
        case .error?, .disconnected?: .fail
        case nil: .none
        }
    }

    private var probeLabel: String {
        switch probeState {
        case .idle: return RedCodeL10n.string("mine_netdiag_probe_idle")
        case .running: return RedCodeL10n.string("mine_netdiag_rechecking")
        case .finished(let result):
            if result.reachable {
                return RedCodeL10n.format("mine_netdiag_probe_ok", result.statusCode ?? 0, result.durationMs)
            }
            let reason = result.statusCode.map { "HTTP \($0)" } ?? result.failureCategory ?? "unknown"
            return RedCodeL10n.format("mine_netdiag_probe_failed", reason)
        }
    }

    private var probeTone: V4SettingsRow.Tone {
        guard let result = probeResult else { return .normal }
        return result.reachable ? .accent : .danger
    }

    private var probeRowState: V4StatusRow.State {
        if isRunning { return .running }
        guard let result = probeResult else { return .none }
        return result.reachable ? .ok : .fail
    }

    static let timeFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateStyle = .none
        formatter.timeStyle = .medium
        return formatter
    }()
}
