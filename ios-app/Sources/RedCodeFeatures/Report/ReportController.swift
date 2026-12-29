import Foundation
import RedCodeCore
import RedCodeNetworking

/// 举报对象：用户或群聊。`ReportView(target:)` 统一入口。
public struct ReportTarget: Equatable, Sendable {
    public let type: ReportTargetType
    public let id: String
    public let title: String
    public let subtitle: String?

    public init(type: ReportTargetType, id: String, title: String, subtitle: String? = nil) {
        self.type = type
        self.id = id
        self.title = title
        self.subtitle = subtitle
    }

    public static func user(id: String, name: String, accountName: String? = nil) -> ReportTarget {
        ReportTarget(type: .user, id: id, title: name, subtitle: accountName.map { RedCodeL10n.format("contacts_id_prefix", $0) })
    }

    public static func group(id: String, name: String, memberCount: Int? = nil) -> ReportTarget {
        ReportTarget(
            type: .room,
            id: id,
            title: name,
            subtitle: memberCount.map { RedCodeL10n.format("contacts_group_member_count", $0) }
        )
    }
}

/// 举报原因：用户举报与群举报的可选项不同（对应 Android 两处屏幕）。
public enum ReportReason: String, CaseIterable, Equatable, Sendable {
    case harassment
    case fraud
    case inappropriateContent
    case spam
    case illegal
    case other

    public static func reasons(for type: ReportTargetType) -> [ReportReason] {
        switch type {
        case .user: return [.harassment, .fraud, .inappropriateContent, .other]
        case .room: return [.spam, .fraud, .illegal, .other]
        case .message: return [.harassment, .fraud, .inappropriateContent, .spam, .illegal, .other]
        }
    }

    /// 服务端原因代码（`POST /reports` 的 `reason`）。
    public var wireValue: String {
        switch self {
        case .harassment: return "harassment"
        case .fraud: return "fraud"
        case .inappropriateContent: return "inappropriate_content"
        case .spam: return "spam"
        case .illegal: return "illegal"
        case .other: return "other"
        }
    }

    public var localizationKey: String {
        switch self {
        case .harassment: return "report_reason_harassment"
        case .fraud: return "report_reason_fraud"
        case .inappropriateContent: return "report_reason_inappropriate_content"
        case .spam: return "report_reason_spam"
        case .illegal: return "report_reason_illegal"
        case .other: return "report_reason_other"
        }
    }
}

public struct ReportScreenshot: Equatable, Identifiable, Sendable {
    public var id: String { key }
    public let key: String
    public let name: String
}

@MainActor
public final class ReportController: ObservableObject {
    public static let detailLimit = 500
    public static let screenshotLimit = 4

    @Published public private(set) var reason: ReportReason?
    @Published public private(set) var detail = ""
    @Published public private(set) var screenshots: [ReportScreenshot] = []
    @Published public private(set) var isUploading = false
    @Published public private(set) var isSubmitting = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var isSuccess = false
    /// 019 FR-033：附带最近 20 条聊天记录（默认勾选；客户端不支持带上下文的举报接口时为 false 且不显示该项）。
    @Published public private(set) var includeRecentMessages: Bool

    public let target: ReportTarget
    private let api: any ReportAPIService
    /// 举报客户端实现了带上下文的接口（`ReportContextAPIService`）时才显示“附带最近聊天记录”。
    public let supportsRecentMessages: Bool

    public init(target: ReportTarget, api: any ReportAPIService) {
        self.target = target
        self.api = api
        supportsRecentMessages = api is any ReportContextAPIService
        includeRecentMessages = supportsRecentMessages
    }

    /// 勾选“附带最近聊天记录”时用户 / 群举报的截图改为可选（服务端取不到会话时仍会要求截图并返回错误）。
    public var screenshotsOptional: Bool {
        supportsRecentMessages && contextOptions.screenshotsOptional(targetType: target.type)
    }

    /// 提交时带上的上下文选项：群举报以被举报群为会话，用户举报缺省取双方私聊（服务端决定）。
    public var contextOptions: ReportContextOptions {
        ReportContextOptions(
            includeRecentMessages: supportsRecentMessages && includeRecentMessages,
            roomID: target.type == .room ? target.id : nil,
            reason: reason?.wireValue
        )
    }

    public func setIncludeRecentMessages(_ include: Bool) {
        guard supportsRecentMessages else { return }
        includeRecentMessages = include
        errorMessage = nil
    }

    public var availableReasons: [ReportReason] { ReportReason.reasons(for: target.type) }
    public var remainingScreenshotSlots: Int { max(Self.screenshotLimit - screenshots.count, 0) }

    /// 与 Android 一致：原因、说明、至少一张截图（勾选附带聊天记录时可不传），且没有上传/提交进行中。
    public var canSubmit: Bool {
        reason != nil
            && !detail.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
            && (screenshotsOptional || !screenshots.isEmpty)
            && !isSubmitting
            && !isUploading
    }

    public func selectReason(_ reason: ReportReason) {
        guard availableReasons.contains(reason) else { return }
        self.reason = reason
        errorMessage = nil
    }

    public func updateDetail(_ text: String) {
        detail = String(text.prefix(Self.detailLimit))
        errorMessage = nil
    }

    public func showError(_ message: String) {
        errorMessage = message
    }

    /// 逐个“签名 -> 直传 -> 提交”；单个失败只记录错误，已成功的仍加入列表（对应 Android 行为）。
    public func uploadScreenshots(_ files: [ReportAttachmentPayload], token: String) async {
        guard !isUploading, !files.isEmpty else { return }
        let allowed = Array(files.prefix(remainingScreenshotSlots))
        guard !allowed.isEmpty else {
            errorMessage = RedCodeL10n.string("contacts_screenshot_limit_reached")
            return
        }
        isUploading = true
        errorMessage = nil
        defer { isUploading = false }

        var uploaded: [ReportScreenshot] = []
        for file in allowed {
            do {
                let key = try await api.uploadAttachment(file, token: token)
                uploaded.append(ReportScreenshot(key: key, name: file.fileName))
            } catch {
                errorMessage = Self.message(for: error, fallback: RedCodeL10n.string("contacts_report_upload_failed"))
            }
        }
        screenshots = Array((screenshots + uploaded).prefix(Self.screenshotLimit))
    }

    public func removeScreenshot(at index: Int) {
        guard !isUploading, screenshots.indices.contains(index) else { return }
        screenshots.remove(at: index)
        errorMessage = nil
    }

    public func submit(token: String) async {
        guard canSubmit else {
            errorMessage = validationMessage()
            return
        }
        isSubmitting = true
        errorMessage = nil
        defer { isSubmitting = false }
        let content = detail.trimmingCharacters(in: .whitespacesAndNewlines)
        let keys = uniqueKeys(screenshots.map(\.key))
        let options = contextOptions
        do {
            if options.includeRecentMessages, let contextAPI = api as? any ReportContextAPIService {
                _ = try await contextAPI.createReport(
                    targetType: target.type,
                    targetID: target.id,
                    content: content,
                    attachmentKeys: keys,
                    context: options,
                    token: token
                )
            } else {
                _ = try await api.createReport(
                    targetType: target.type,
                    targetID: target.id,
                    content: content,
                    attachmentKeys: keys,
                    token: token
                )
            }
            isSuccess = true
        } catch {
            errorMessage = Self.message(for: error, fallback: RedCodeL10n.string("contacts_report_failed"))
        }
    }

    private func uniqueKeys(_ keys: [String]) -> [String] {
        var seen = Set<String>()
        return keys.filter { seen.insert($0).inserted }
    }

    private func validationMessage() -> String {
        if reason == nil { return RedCodeL10n.string("contacts_report_need_reason") }
        if detail.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return RedCodeL10n.string("contacts_report_need_detail") }
        if screenshots.isEmpty, !screenshotsOptional { return RedCodeL10n.string("contacts_report_need_screenshot") }
        return RedCodeL10n.string("contacts_report_wait_upload")
    }

    static func message(for error: Error, fallback: String) -> String {
        RedCodeUserText.message(for: error, fallback: fallback)
    }
}
