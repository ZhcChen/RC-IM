import Foundation
import RedCodeCore

/// 管理后台下发的诊断日志上报任务。
public struct DiagnosticLogRequestItem: Decodable, Equatable, Identifiable, Sendable {
    public let id: String
    public let platform: String
    public let days: Int
    public let silent: Bool
    public let reason: String?
    public let expiresAt: String
    public let createdAt: String

    public init(
        id: String,
        platform: String = "all",
        days: Int = 3,
        silent: Bool = false,
        reason: String? = nil,
        expiresAt: String = "",
        createdAt: String = ""
    ) {
        self.id = id
        self.platform = platform
        self.days = days
        self.silent = silent
        self.reason = reason
        self.expiresAt = expiresAt
        self.createdAt = createdAt
    }

    private enum CodingKeys: String, CodingKey {
        case id, platform, days, silent, reason
        case expiresAt = "expires_at"
        case createdAt = "created_at"
    }
}

public struct PendingDiagnosticLogResponse: Decodable, Equatable, Sendable {
    public let requests: [DiagnosticLogRequestItem]

    public init(requests: [DiagnosticLogRequestItem]) {
        self.requests = requests
    }
}

public struct CompleteDiagnosticLogPayload: Encodable, Equatable, Sendable {
    public let diagnosticLogKey: String
    public let clientInfo: FeedbackClientInfo?

    public init(diagnosticLogKey: String, clientInfo: FeedbackClientInfo?) {
        self.diagnosticLogKey = diagnosticLogKey
        self.clientInfo = clientInfo
    }

    private enum CodingKeys: String, CodingKey {
        case diagnosticLogKey = "diagnostic_log_key"
        case clientInfo = "client_info"
    }
}

public struct SimpleDiagnosticLogResult: Decodable, Equatable, Sendable {
    public let success: Bool
    public let status: String

    public init(success: Bool, status: String) {
        self.success = success
        self.status = status
    }
}

public enum DiagnosticLogRequestEndpoint {
    public static func pending(platform: String) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/diagnostic-logs/pending",
            queryItems: [URLQueryItem(name: "platform", value: platform)]
        )
    }

    public static func complete(requestID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/diagnostic-logs/\(requestID)/complete")
    }

    public static func decline(requestID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/diagnostic-logs/\(requestID)/decline")
    }
}

public protocol DiagnosticLogRequestAPIService: Sendable {
    func fetchPending(platform: String, token: String) async throws -> [DiagnosticLogRequestItem]
    func complete(requestID: String, key: String, clientInfo: FeedbackClientInfo?, token: String) async throws
    func decline(requestID: String, token: String) async throws
}

public struct DiagnosticLogRequestAPIClient: DiagnosticLogRequestAPIService {
    private let apiClient: APIClient

    public init(environment: RedCodeEnvironment, transport: (any HTTPTransport)? = nil) {
        self.apiClient = APIClient(environment: environment, transport: transport ?? URLSessionHTTPTransport())
    }

    public func fetchPending(platform: String, token: String) async throws -> [DiagnosticLogRequestItem] {
        let response: PendingDiagnosticLogResponse = try await apiClient.get(
            DiagnosticLogRequestEndpoint.pending(platform: platform),
            bearerToken: token,
            as: PendingDiagnosticLogResponse.self
        )
        return response.requests
    }

    public func complete(requestID: String, key: String, clientInfo: FeedbackClientInfo?, token: String) async throws {
        let _: SimpleDiagnosticLogResult = try await apiClient.post(
            DiagnosticLogRequestEndpoint.complete(requestID: requestID),
            body: CompleteDiagnosticLogPayload(diagnosticLogKey: key, clientInfo: clientInfo),
            bearerToken: token,
            as: SimpleDiagnosticLogResult.self
        )
    }

    public func decline(requestID: String, token: String) async throws {
        let _: SimpleDiagnosticLogResult = try await apiClient.post(
            DiagnosticLogRequestEndpoint.decline(requestID: requestID),
            body: EmptyRequestBody(),
            bearerToken: token,
            as: SimpleDiagnosticLogResult.self
        )
    }
}

private struct EmptyRequestBody: Encodable {}
