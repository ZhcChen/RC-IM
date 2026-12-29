import Foundation
import RedCodeCore

// 举报接口：POST /reports 与 /reports/attachments/signature|commit（api/src/handlers/report.rs）。
// Android 对照 data/reports/*。

public enum ReportTargetType: String, Codable, Equatable, Sendable {
    case room
    case user
    /// 单条消息（`room_id` 为所在会话，可带 `message_snapshot`）。
    case message
}

public enum ReportAPIEndpoint: Sendable {
    public static let attachmentSignature = APIEndpoint(method: .post, path: "/reports/attachments/signature")
    public static let attachmentCommit = APIEndpoint(method: .post, path: "/reports/attachments/commit")
    public static let create = APIEndpoint(method: .post, path: "/reports")
}

public struct ReportAttachmentSignatureRequest: Encodable, Equatable, Sendable {
    public let filename: String?
    public let contentType: String
    public let fileSize: Int64

    public init(filename: String?, contentType: String, fileSize: Int64) {
        self.filename = filename
        self.contentType = contentType
        self.fileSize = fileSize
    }

    private enum CodingKeys: String, CodingKey {
        case filename
        case contentType = "content_type"
        case fileSize = "file_size"
    }
}

public struct ReportAttachmentSignatureResponse: Decodable, Equatable, Sendable {
    public let success: Bool
    public let message: String
    public let key: String?
    public let signature: DirectUploadSignature?

    public init(success: Bool, message: String = "", key: String? = nil, signature: DirectUploadSignature? = nil) {
        self.success = success
        self.message = message
        self.key = key
        self.signature = signature
    }

    private enum CodingKeys: String, CodingKey { case success, message, key, signature }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        success = try container.decodeIfPresent(Bool.self, forKey: .success) ?? false
        message = try container.decodeIfPresent(String.self, forKey: .message) ?? ""
        key = try container.decodeIfPresent(String.self, forKey: .key)
        signature = try container.decodeIfPresent(DirectUploadSignature.self, forKey: .signature)
    }
}

public struct ReportAttachmentCommitRequest: Encodable, Equatable, Sendable {
    public let key: String
    public let fileSize: Int64?

    public init(key: String, fileSize: Int64?) {
        self.key = key
        self.fileSize = fileSize
    }

    private enum CodingKeys: String, CodingKey {
        case key
        case fileSize = "file_size"
    }
}

public struct ReportSimpleResponse: Decodable, Equatable, Sendable {
    public let success: Bool
    public let message: String

    public init(success: Bool, message: String = "") {
        self.success = success
        self.message = message
    }

    private enum CodingKeys: String, CodingKey { case success, message }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        success = try container.decodeIfPresent(Bool.self, forKey: .success) ?? false
        message = try container.decodeIfPresent(String.self, forKey: .message) ?? ""
    }
}

public struct CreateReportRequest: Encodable, Equatable, Sendable {
    public let targetType: ReportTargetType
    public let targetID: String
    public let content: String
    public let attachmentKeys: [String]

    public init(targetType: ReportTargetType, targetID: String, content: String, attachmentKeys: [String]) {
        self.targetType = targetType
        self.targetID = targetID
        self.content = content
        self.attachmentKeys = attachmentKeys
    }

    private enum CodingKeys: String, CodingKey {
        case targetType = "target_type"
        case targetID = "target_id"
        case content
        case attachmentKeys = "attachment_keys"
    }
}

public struct CreateReportResponse: Decodable, Equatable, Sendable {
    public let success: Bool
    public let message: String
    public let reportID: String

    public init(success: Bool, message: String = "", reportID: String = "") {
        self.success = success
        self.message = message
        self.reportID = reportID
    }

    private enum CodingKeys: String, CodingKey {
        case success
        case message
        case reportID = "report_id"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        success = try container.decodeIfPresent(Bool.self, forKey: .success) ?? false
        message = try container.decodeIfPresent(String.self, forKey: .message) ?? ""
        reportID = try container.decodeIfPresent(String.self, forKey: .reportID) ?? ""
    }
}

/// 待上传的举报截图（内存数据，最多 4 张，由调用方保证体积合理）。
public struct ReportAttachmentPayload: Equatable, Sendable {
    public let fileName: String
    public let contentType: String
    public let data: Data

    public init(fileName: String, contentType: String, data: Data) {
        self.fileName = fileName
        self.contentType = contentType
        self.data = data
    }
}

public protocol ReportAPIService: Sendable {
    /// 签名 -> 直传 -> 提交，返回附件 key。
    func uploadAttachment(_ payload: ReportAttachmentPayload, token: String) async throws -> String
    /// 提交举报，返回服务端提示文案。
    func createReport(
        targetType: ReportTargetType,
        targetID: String,
        content: String,
        attachmentKeys: [String],
        token: String
    ) async throws -> String
}

public struct ReportAPIClient: ReportAPIService {
    private let apiClient: APIClient
    /// 模块内可见：019 带上下文的举报（FeedbackAPI.swift）复用同一个 APIClient。
    var apiClientForContext: APIClient { apiClient }
    private let directTransport: any HTTPTransport

    public init(apiClient: APIClient, directTransport: any HTTPTransport = URLSessionHTTPTransport()) {
        self.apiClient = apiClient
        self.directTransport = directTransport
    }

    public init(environment: RedCodeEnvironment, directTransport: any HTTPTransport = URLSessionHTTPTransport()) {
        self.apiClient = APIClient(environment: environment)
        self.directTransport = directTransport
    }

    /// 复用好友客户端的 `APIClient`（同一环境、同一传输层），供应用装配处无需新增依赖。
    public init(friendClient: FriendAPIClient) {
        self.init(apiClient: friendClient.apiClient)
    }

    public func uploadAttachment(_ payload: ReportAttachmentPayload, token: String) async throws -> String {
        guard !payload.data.isEmpty else {
            throw NetworkFailure(kind: .invalidResponse, message: "截图文件为空")
        }
        let size = Int64(payload.data.count)
        let response = try await apiClient.post(
            ReportAPIEndpoint.attachmentSignature,
            body: ReportAttachmentSignatureRequest(
                filename: payload.fileName,
                contentType: payload.contentType,
                fileSize: size
            ),
            bearerToken: token,
            as: ReportAttachmentSignatureResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message.nonEmpty ?? "获取截图上传签名失败")
        }
        guard let signature = response.signature else {
            throw NetworkFailure(kind: .decoding, message: "上传签名响应缺少上传地址")
        }
        guard let key = (response.key?.nonEmpty ?? signature.key?.nonEmpty) else {
            throw NetworkFailure(kind: .decoding, message: "上传签名响应缺少 key")
        }

        try await upload(data: payload.data, using: signature, defaultContentType: payload.contentType)

        let commit = try await apiClient.post(
            ReportAPIEndpoint.attachmentCommit,
            body: ReportAttachmentCommitRequest(key: key, fileSize: size),
            bearerToken: token,
            as: ReportSimpleResponse.self
        )
        guard commit.success else {
            throw NetworkFailure(kind: .server, message: commit.message.nonEmpty ?? "截图上传提交失败")
        }
        return key
    }

    public func createReport(
        targetType: ReportTargetType,
        targetID: String,
        content: String,
        attachmentKeys: [String],
        token: String
    ) async throws -> String {
        let response = try await apiClient.post(
            ReportAPIEndpoint.create,
            body: CreateReportRequest(
                targetType: targetType,
                targetID: targetID.trimmingCharacters(in: .whitespacesAndNewlines),
                content: content,
                attachmentKeys: attachmentKeys
            ),
            bearerToken: token,
            as: CreateReportResponse.self
        )
        guard response.success else {
            throw NetworkFailure(kind: .server, message: response.message.nonEmpty ?? "举报提交失败")
        }
        return response.message
    }

    func upload(data: Data, using signature: DirectUploadSignature, defaultContentType: String?) async throws {
        var request = URLRequest(url: signature.url)
        request.httpMethod = signature.method.rawValue
        request.httpBody = data
        for (name, value) in signature.headers {
            request.setValue(value, forHTTPHeaderField: name)
        }
        if let defaultContentType, !defaultContentType.isEmpty {
            request.setValue(
                request.value(forHTTPHeaderField: "Content-Type") ?? defaultContentType,
                forHTTPHeaderField: "Content-Type"
            )
        }
        let (_, response) = try await directTransport.data(for: request)
        guard (200...299).contains(response.statusCode) else {
            throw NetworkFailure.http(
                statusCode: response.statusCode,
                message: NetworkFailure.objectStorageMessage(statusCode: response.statusCode)
            )
        }
    }
}

private extension String {
    var nonEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}
