import Foundation
import RedCodeCore
import RedCodeNetworking
import SwiftUI

/// 管理后台下发的诊断日志上报协调器：
/// - 服务端已将内部/测试账号校验后标记 `silent = true`，本端收到后直接后台静默上传；
/// - 普通账号恒为 `silent = false`，必须弹出全局确认窗由用户同意后才上传。
@MainActor
public final class DiagnosticLogRequestCoordinator: ObservableObject {
    @Published public private(set) var activePrompt: DiagnosticLogRequestItem?
    @Published public private(set) var isUploading = false

    private let api: any DiagnosticLogRequestAPIService
    private let feedbackAPI: any FeedbackAPIService
    private let tokenProvider: @MainActor () -> String?
    private let logBuilder: @MainActor (_ days: Int) async -> Data?
    private let clientInfoProvider: @MainActor () -> FeedbackClientInfo?
    private let platform: String
    private let minInterval: TimeInterval

    private var inFlightIDs = Set<String>()
    private var handledIDs = Set<String>()
    private var promptQueue: [DiagnosticLogRequestItem] = []
    private var lastCheckAt: Date?
    private var isChecking = false

    public init(
        api: any DiagnosticLogRequestAPIService,
        feedbackAPI: any FeedbackAPIService,
        platform: String,
        tokenProvider: @escaping @MainActor () -> String?,
        logBuilder: @escaping @MainActor (_ days: Int) async -> Data?,
        clientInfoProvider: @escaping @MainActor () -> FeedbackClientInfo? = { nil },
        minInterval: TimeInterval = 15
    ) {
        self.api = api
        self.feedbackAPI = feedbackAPI
        self.platform = platform
        self.tokenProvider = tokenProvider
        self.logBuilder = logBuilder
        self.clientInfoProvider = clientInfoProvider
        self.minInterval = minInterval
    }

    public func checkPending(force: Bool = false) async {
        guard !isChecking, let token = tokenProvider(), !token.isEmpty else { return }
        if !force, let lastCheckAt, Date().timeIntervalSince(lastCheckAt) < minInterval {
            return
        }
        isChecking = true
        lastCheckAt = Date()
        defer { isChecking = false }

        do {
            let items = try await api.fetchPending(platform: platform, token: token)
            for item in items {
                guard !handledIDs.contains(item.id), !inFlightIDs.contains(item.id) else { continue }
                if item.silent {
                    inFlightIDs.insert(item.id)
                    Task { await self.performUpload(item: item, token: token) }
                } else if activePrompt?.id != item.id && !promptQueue.contains(where: { $0.id == item.id }) {
                    if activePrompt == nil {
                        activePrompt = item
                    } else {
                        promptQueue.append(item)
                    }
                }
            }
        } catch {
            AppLog.warn("diag-req", "fetch pending failed", error: error)
        }
    }

    public func approveActivePrompt() {
        guard let item = activePrompt, !isUploading, let token = tokenProvider(), !token.isEmpty else { return }
        inFlightIDs.insert(item.id)
        isUploading = true
        Task {
            await performUpload(item: item, token: token)
            isUploading = false
            advancePrompt()
        }
    }

    public func declineActivePrompt() {
        guard let item = activePrompt, !isUploading, !inFlightIDs.contains(item.id) else { return }
        handledIDs.insert(item.id)
        let token = tokenProvider()
        advancePrompt()
        guard let token, !token.isEmpty else { return }
        Task {
            try? await api.decline(requestID: item.id, token: token)
        }
    }

    public func reset() {
        activePrompt = nil
        promptQueue.removeAll()
        inFlightIDs.removeAll()
        handledIDs.removeAll()
        lastCheckAt = nil
        isUploading = false
    }

    private func advancePrompt() {
        if promptQueue.isEmpty {
            activePrompt = nil
        } else {
            activePrompt = promptQueue.removeFirst()
        }
    }

    private func performUpload(item: DiagnosticLogRequestItem, token: String) async {
        defer { inFlightIDs.remove(item.id) }
        guard let data = await logBuilder(item.days), !data.isEmpty else {
            AppLog.warn("diag-req", "no diagnostic logs available id=\(item.id)")
            handledIDs.insert(item.id)
            return
        }
        do {
            let key = try await feedbackAPI.uploadFeedbackAttachment(
                FeedbackAttachmentPayload(purpose: .diagnosticLog, contentType: "text/plain", data: data),
                token: token
            )
            try await api.complete(
                requestID: item.id,
                key: key,
                clientInfo: clientInfoProvider(),
                token: token
            )
            handledIDs.insert(item.id)
            AppLog.info("diag-req", "uploaded id=\(item.id) silent=\(item.silent) bytes=\(data.count)")
        } catch {
            AppLog.warn("diag-req", "upload failed id=\(item.id)", error: error)
        }
    }
}

private struct DiagnosticLogPromptHostModifier: ViewModifier {
    @ObservedObject var coordinator: DiagnosticLogRequestCoordinator

    func body(content: Content) -> some View {
        ZStack {
            content
            if let request = coordinator.activePrompt {
                V4CenteredOverlay(dimTap: nil) {
                    V4AlertPanel(
                        title: RedCodeL10n.string("diag_req_title"),
                        message: messageText(for: request),
                        actions: [
                            V4AlertAction(
                                title: RedCodeL10n.string("diag_req_decline"),
                                role: .normal,
                                identifier: "diag-req-decline"
                            ) {
                                coordinator.declineActivePrompt()
                            },
                            V4AlertAction(
                                title: RedCodeL10n.string(coordinator.isUploading ? "diag_req_uploading" : "diag_req_confirm"),
                                role: .primary,
                                identifier: "diag-req-confirm"
                            ) {
                                coordinator.approveActivePrompt()
                            },
                        ]
                    ) {
                        EmptyView()
                    }
                }
                .zIndex(8)
            }
        }
    }

    private func messageText(for request: DiagnosticLogRequestItem) -> String {
        let base = RedCodeL10n.format("diag_req_body", request.days)
        guard let reason = request.reason?.trimmingCharacters(in: .whitespacesAndNewlines), !reason.isEmpty else {
            return base
        }
        return base + "\n" + RedCodeL10n.format("diag_req_reason", reason)
    }
}

public extension View {
    /// 挂在 `redCodeUpdateHost` 之内（zIndex 8，低于更新弹窗 9 / 10），不占用 `.sheet` / `.alert`。
    func redCodeDiagnosticLogPrompt(_ coordinator: DiagnosticLogRequestCoordinator) -> some View {
        modifier(DiagnosticLogPromptHostModifier(coordinator: coordinator))
    }
}
