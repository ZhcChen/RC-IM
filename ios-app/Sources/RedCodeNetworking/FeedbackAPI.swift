import CryptoKit
import Foundation
import RedCodeCore

// 019 FR-032 反馈：分类、截图（≤4）、诊断日志与设备信息（profile-qr-settings.md 第 6 节）。
// 附件签名直传：`POST /feedbacks/attachments/signature` → 直传对象存储 → `POST /feedbacks/attachments/commit`。
// 旧接口 `SettingsAPIService.submitFeedback(content:contact:)` 保持不变。

public enum FeedbackCategory: String, CaseIterable, Equatable, Sendable {
    case experience
    case feature
    case performance
    case other
}

public enum FeedbackAttachmentPurpose: String, Equatable, Sendable {
    case screenshot
    case diagnosticLog = "diagnostic_log"

    /// 服务端大小上限。
    public var maxBytes: Int {
        switch self {
        case .screenshot: 10 * 1_048_576
        case .diagnosticLog: 5 * 1_048_576
        }
    }
}

/// 待上传的反馈附件（内存数据）。
public struct FeedbackAttachmentPayload: Equatable, Sendable {
    public let purpose: FeedbackAttachmentPurpose
    public let contentType: String
    public let data: Data

    public init(purpose: FeedbackAttachmentPurpose, contentType: String, data: Data) {
        self.purpose = purpose
        self.contentType = contentType
        self.data = data
    }
}

/// `client_info`：只接受这 6 个字段（各 ≤128 字符），由客户端脱敏（不含令牌、消息正文、手机号）。
public struct FeedbackClientInfo: Codable, Equatable, Sendable {
    public var appVersion: String?
    public var build: String?
    public var platform: String?
    public var os: String?
    public var model: String?
    public var network: String?

    public init(appVersion: String? = nil, build: String? = nil, platform: String? = nil, os: String? = nil, model: String? = nil, network: String? = nil) {
        self.appVersion = appVersion.map(Self.clip)
        self.build = build.map(Self.clip)
        self.platform = platform.map(Self.clip)
        self.os = os.map(Self.clip)
        self.model = model.map(Self.clip)
        self.network = network.map(Self.clip)
    }

    static func clip(_ value: String) -> String { String(value.prefix(128)) }

    private enum CodingKeys: String, CodingKey {
        case appVersion = "app_version"
        case build, platform, os, model, network
    }
}

/// `POST /feedbacks` 的完整请求（019）。
public struct FeedbackSubmission: Encodable, Equatable, Sendable {
    public static let maxContentLength = 2_000
    public static let maxScreenshots = 4

    public let content: String
    public let contact: String?
    public let category: FeedbackCategory?
    public let attachmentKeys: [String]
    public let diagnosticLogKey: String?
    public let clientInfo: FeedbackClientInfo?

    public init(
        content: String,
        contact: String? = nil,
        category: FeedbackCategory? = nil,
        attachmentKeys: [String] = [],
        diagnosticLogKey: String? = nil,
        clientInfo: FeedbackClientInfo? = nil
    ) throws {
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { throw NetworkFailure(kind: .unknown, message: "反馈内容不能为空") }
        guard trimmed.count <= Self.maxContentLength else {
            throw NetworkFailure(kind: .unknown, message: "反馈内容最多 \(Self.maxContentLength) 字")
        }
        var seen = Set<String>()
        let keys = attachmentKeys.filter { !$0.isEmpty && seen.insert($0).inserted }
        guard keys.count <= Self.maxScreenshots else {
            throw NetworkFailure(kind: .unknown, message: "最多 \(Self.maxScreenshots) 张截图")
        }
        self.content = trimmed
        let contact = contact?.trimmingCharacters(in: .whitespacesAndNewlines)
        self.contact = (contact?.isEmpty ?? true) ? nil : contact
        self.category = category
        self.attachmentKeys = keys
        self.diagnosticLogKey = diagnosticLogKey
        self.clientInfo = clientInfo
    }

    private enum CodingKeys: String, CodingKey {
        case content, contact, category
        case attachmentKeys = "attachment_keys"
        case diagnosticLogKey = "diagnostic_log_key"
        case clientInfo = "client_info"
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(content, forKey: .content)
        try c.encodeIfPresent(contact, forKey: .contact)
        try c.encodeIfPresent(category?.rawValue, forKey: .category)
        if !attachmentKeys.isEmpty { try c.encode(attachmentKeys, forKey: .attachmentKeys) }
        try c.encodeIfPresent(diagnosticLogKey, forKey: .diagnosticLogKey)
        try c.encodeIfPresent(clientInfo, forKey: .clientInfo)
    }
}

public struct FeedbackSubmitResult: Decodable, Equatable, Sendable {
    public let success: Bool
    public let message: String
    public let feedbackID: String?

    public init(success: Bool, message: String = "", feedbackID: String? = nil) {
        self.success = success
        self.message = message
        self.feedbackID = feedbackID
    }

    private enum CodingKeys: String, CodingKey {
        case success, message
        case feedbackID = "feedback_id"
    }

    public init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        success = ((try? c.decodeIfPresent(Bool.self, forKey: .success)) ?? nil) ?? false
        message = ((try? c.decodeIfPresent(String.self, forKey: .message)) ?? nil) ?? ""
        feedbackID = (try? c.decodeIfPresent(String.self, forKey: .feedbackID)) ?? nil
    }
}

public enum FeedbackEndpoint: Sendable {
    public static let attachmentSignature = APIEndpoint(method: .post, path: "/feedbacks/attachments/signature")
    public static let attachmentCommit = APIEndpoint(method: .post, path: "/feedbacks/attachments/commit")
    public static let submit = APIEndpoint(method: .post, path: "/feedbacks")
}

private struct FeedbackSignatureRequest: Encodable {
    let purpose: String
    let contentType: String
    let fileSize: Int64
    let hashValue: String
    let hashAlg: Int

    private enum CodingKeys: String, CodingKey {
        case purpose
        case contentType = "content_type"
        case fileSize = "file_size"
        case hashValue = "hash_value"
        case hashAlg = "hash_alg"
    }
}

private struct FeedbackCommitRequest: Encodable {
    let key: String
}

public protocol FeedbackAPIService: Sendable {
    /// 签名 → 直传 → 提交，返回对象 key。
    func uploadFeedbackAttachment(_ payload: FeedbackAttachmentPayload, token: String) async throws -> String
    func submitFeedback(_ submission: FeedbackSubmission, token: String) async throws -> FeedbackSubmitResult
}

public struct FeedbackAPIClient: FeedbackAPIService {
    private let apiClient: APIClient
    private let directTransport: any HTTPTransport

    public init(apiClient: APIClient, directTransport: any HTTPTransport = URLSessionHTTPTransport()) {
        self.apiClient = apiClient
        self.directTransport = directTransport
    }

    public init(environment: RedCodeEnvironment, directTransport: any HTTPTransport = URLSessionHTTPTransport()) {
        self.init(apiClient: APIClient(environment: environment), directTransport: directTransport)
    }

    static func sha256Hex(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    public func uploadFeedbackAttachment(_ payload: FeedbackAttachmentPayload, token: String) async throws -> String {
        guard !payload.data.isEmpty else { throw NetworkFailure(kind: .invalidResponse, message: "附件为空") }
        guard payload.data.count <= payload.purpose.maxBytes else {
            throw NetworkFailure(kind: .invalidResponse, message: "附件超过大小上限")
        }
        let response = try await apiClient.post(
            FeedbackEndpoint.attachmentSignature,
            body: FeedbackSignatureRequest(
                purpose: payload.purpose.rawValue,
                contentType: payload.contentType,
                fileSize: Int64(payload.data.count),
                hashValue: Self.sha256Hex(payload.data),
                hashAlg: 2
            ),
            bearerToken: token,
            as: ReportAttachmentSignatureResponse.self
        )
        guard response.success, let signature = response.signature else {
            throw NetworkFailure(kind: .server, message: response.message.isEmpty ? "获取附件上传签名失败" : response.message)
        }
        guard let key = [response.key, signature.key].compactMap({ $0 }).first(where: { !$0.isEmpty }) else {
            throw NetworkFailure(kind: .decoding, message: "上传签名响应缺少 key")
        }
        var request = URLRequest(url: signature.url)
        request.httpMethod = signature.method.rawValue
        request.httpBody = payload.data
        for (name, value) in signature.headers { request.setValue(value, forHTTPHeaderField: name) }
        if request.value(forHTTPHeaderField: "Content-Type") == nil {
            request.setValue(payload.contentType, forHTTPHeaderField: "Content-Type")
        }
        let (_, http) = try await directTransport.data(for: request)
        guard (200...299).contains(http.statusCode) else {
            throw NetworkFailure.http(statusCode: http.statusCode, message: NetworkFailure.objectStorageMessage(statusCode: http.statusCode))
        }
        let commit = try await apiClient.post(
            FeedbackEndpoint.attachmentCommit,
            body: FeedbackCommitRequest(key: key),
            bearerToken: token,
            as: ReportSimpleResponse.self
        )
        guard commit.success else {
            throw NetworkFailure(kind: .server, message: commit.message.isEmpty ? "附件上传提交失败" : commit.message)
        }
        return key
    }

    public func submitFeedback(_ submission: FeedbackSubmission, token: String) async throws -> FeedbackSubmitResult {
        let result = try await apiClient.post(FeedbackEndpoint.submit, body: submission, bearerToken: token, as: FeedbackSubmitResult.self)
        guard result.success else {
            throw NetworkFailure(kind: .server, message: result.message.isEmpty ? "反馈提交失败" : result.message)
        }
        return result
    }
}

// MARK: - 举报附带最近聊天记录（019 FR-033）

/// E2EE / relay_only 运行时客户端提交的最近消息（≤20 条，服务端标 `client_supplied`）。
public struct ReportContextMessage: Encodable, Equatable, Sendable {
    public struct Attachment: Encodable, Equatable, Sendable {
        public let type: String
        public let name: String?

        public init(type: String, name: String?) {
            self.type = type
            self.name = name
        }
    }

    /// `text` 上限（Unicode 标量，与服务端 `REPORT_CONTEXT_TEXT_MAX_CHARS` 一致）。
    public static let maxTextLength = 2_000

    public let messageID: String
    public let senderID: String
    public let senderName: String
    public let messageType: String
    public let text: String
    public let createdAt: Date
    public let attachments: [Attachment]

    public init(messageID: String, senderID: String, senderName: String, messageType: String, text: String, createdAt: Date, attachments: [Attachment] = []) {
        self.messageID = messageID
        self.senderID = senderID
        self.senderName = senderName
        self.messageType = messageType
        // 服务端按 Unicode 标量计 2000（Rust `chars().count()`），不能按字素簇截（表情组合会超长导致整次举报 400）。
        self.text = String(String.UnicodeScalarView(text.unicodeScalars.prefix(Self.maxTextLength)))
        self.createdAt = createdAt
        self.attachments = Array(attachments.prefix(10))
    }

    private enum CodingKeys: String, CodingKey {
        case messageID = "message_id"
        case senderID = "sender_id"
        case senderName = "sender_name"
        case messageType = "message_type"
        case text
        case createdAt = "created_at"
        case attachments
    }

    public func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(messageID, forKey: .messageID)
        try c.encode(senderID, forKey: .senderID)
        try c.encode(senderName, forKey: .senderName)
        try c.encode(messageType, forKey: .messageType)
        try c.encode(text, forKey: .text)
        try c.encode(UserSettingsDate.string(from: createdAt), forKey: .createdAt)
        try c.encode(attachments, forKey: .attachments)
    }
}

/// 举报的 019 扩展字段。
public struct ReportContextOptions: Equatable, Sendable {
    public static let maxContextMessages = 20

    /// 附带最近 20 条聊天记录（三端默认勾选）。
    public var includeRecentMessages: Bool
    /// `user` 举报指定的共同会话（缺省取双方私聊）；`message` 举报的会话。
    public var roomID: String?
    /// E2EE / relay_only 时客户端提交的最近消息；非 E2EE 时服务端忽略。
    public var contextMessages: [ReportContextMessage]
    /// 举报原因代码（`harassment` / `fraud` / `inappropriate_content` / `spam` / `illegal` / `other`）；nil 不带。
    public var reason: String?
    /// 仅 `message` 举报：举报人看到的消息明文与类型（E2EE 消息服务端只有密文）。
    public var messageSnapshot: ReportMessageSnapshot?

    public init(
        includeRecentMessages: Bool = true,
        roomID: String? = nil,
        contextMessages: [ReportContextMessage] = [],
        reason: String? = nil,
        messageSnapshot: ReportMessageSnapshot? = nil
    ) {
        self.includeRecentMessages = includeRecentMessages
        self.roomID = roomID
        self.contextMessages = Array(contextMessages.suffix(Self.maxContextMessages))
        self.reason = reason
        self.messageSnapshot = messageSnapshot
    }

    /// 截图可选（勾选附带记录且有会话时）；否则 `room` / `user` 举报至少 1 张截图。
    public func screenshotsOptional(targetType: ReportTargetType) -> Bool {
        guard includeRecentMessages else { return false }
        switch targetType {
        case .room, .user, .message: return true
        }
    }
}

private struct CreateReportWithContextRequest: Encodable {
    let base: CreateReportRequest
    let options: ReportContextOptions

    private enum CodingKeys: String, CodingKey {
        case targetType = "target_type"
        case targetID = "target_id"
        case content
        case attachmentKeys = "attachment_keys"
        case includeRecentMessages = "include_recent_messages"
        case roomID = "room_id"
        case contextMessages = "context_messages"
        case reason
        case messageSnapshot = "message_snapshot"
    }

    func encode(to encoder: Encoder) throws {
        var c = encoder.container(keyedBy: CodingKeys.self)
        try c.encode(base.targetType, forKey: .targetType)
        try c.encode(base.targetID, forKey: .targetID)
        try c.encode(base.content, forKey: .content)
        try c.encode(base.attachmentKeys, forKey: .attachmentKeys)
        try c.encode(options.includeRecentMessages, forKey: .includeRecentMessages)
        try c.encodeIfPresent(options.roomID, forKey: .roomID)
        if options.includeRecentMessages, !options.contextMessages.isEmpty {
            try c.encode(options.contextMessages, forKey: .contextMessages)
        }
        if let reason = options.reason?.trimmingCharacters(in: .whitespacesAndNewlines), !reason.isEmpty {
            try c.encode(reason, forKey: .reason)
        }
        if base.targetType == .message, let snapshot = options.messageSnapshot {
            try c.encode(snapshot, forKey: .messageSnapshot)
        }
    }
}

/// 带上下文的举报（旧协议 `ReportAPIService.createReport` 保持不变）。
public protocol ReportContextAPIService: Sendable {
    func createReport(
        targetType: ReportTargetType,
        targetID: String,
        content: String,
        attachmentKeys: [String],
        context: ReportContextOptions,
        token: String
    ) async throws -> String
}

extension ReportAPIClient: ReportContextAPIService {
    public func createReport(
        targetType: ReportTargetType,
        targetID: String,
        content: String,
        attachmentKeys: [String],
        context: ReportContextOptions,
        token: String
    ) async throws -> String {
        let base = CreateReportRequest(
            targetType: targetType,
            targetID: targetID.trimmingCharacters(in: .whitespacesAndNewlines),
            content: content,
            attachmentKeys: attachmentKeys
        )
        let response = try await apiClientForContext.post(
            ReportAPIEndpoint.create,
            body: CreateReportWithContextRequest(base: base, options: context),
            bearerToken: token,
            as: CreateReportResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message.isEmpty ? "举报提交失败" : response.message)
        }
        return response.message
    }
}

/// `message` 举报的客户端消息快照（`text` ≤2000 字符，按 Unicode 标量截断）。
public struct ReportMessageSnapshot: Encodable, Equatable, Sendable {
    public static let maxTextLength = 2_000

    public let text: String?
    public let messageType: String?

    public init(text: String?, messageType: String?) {
        self.text = text.map { String(String.UnicodeScalarView($0.unicodeScalars.prefix(Self.maxTextLength))) }
        self.messageType = messageType
    }

    private enum CodingKeys: String, CodingKey {
        case text
        case messageType = "message_type"
    }
}
