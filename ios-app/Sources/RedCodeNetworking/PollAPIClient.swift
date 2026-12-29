import Foundation
import RedCodeCore

public struct ChatPoll: Decodable, Equatable, Sendable {
    public struct Details: Decodable, Equatable, Sendable {
        public let id: String
        public let roomID: String
        public let creatorID: String
        public let question: String
        public let multiple: Bool
        public let closedAt: String?
        enum CodingKeys: String, CodingKey {
            case id, question, multiple
            case roomID = "room_id", creatorID = "creator_id", closedAt = "closed_at"
        }
    }
    public struct Option: Decodable, Equatable, Identifiable, Sendable {
        public let id: String
        public let label: String
        public let position: Int
        public let voteCount: Int
        enum CodingKeys: String, CodingKey { case id, label, position; case voteCount = "vote_count" }
    }
    public let poll: Details
    public let options: [Option]
    public let myOptionIDs: [String]
    enum CodingKeys: String, CodingKey { case poll, options; case myOptionIDs = "my_option_ids" }
}

public struct CreatePollRequest: Encodable, Equatable, Sendable {
    public let roomID: String
    public let question: String
    public let multiple: Bool
    public let options: [String]
    public init(roomID: String, question: String, multiple: Bool, options: [String]) throws {
        let question = question.trimmingCharacters(in: .whitespacesAndNewlines)
        let options = options.map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }
        guard !question.isEmpty, question.unicodeScalars.count <= 500,
              (2...12).contains(options.count),
              options.allSatisfy({ !$0.isEmpty && $0.unicodeScalars.count <= 200 }) else {
            throw NetworkFailure(kind: .invalidResponse, message: "问题需为 1–500 字，选项需为 2–12 个且每项 1–200 字")
        }
        self.roomID = roomID; self.question = question; self.multiple = multiple; self.options = options
    }
    enum CodingKeys: String, CodingKey { case roomID = "room_id"; case question, multiple, options }
}

public protocol PollAPIService: Sendable {
    func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll
    func get(id: String, token: String) async throws -> ChatPoll
    func vote(id: String, optionIDs: [String], token: String) async throws
    func clear(id: String, token: String) async throws
    func close(id: String, token: String) async throws
    func runtime() async throws -> MessageRuntimeSettings
}

public struct PollAPIClient: PollAPIService {
    private let client: APIClient
    public init(apiClient: APIClient) { client = apiClient }
    public init(environment: RedCodeEnvironment) { client = APIClient(environment: environment) }
    public func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll {
        try await client.post(APIEndpoint(method: .post, path: "/polls"), body: request, bearerToken: token)
    }
    public func get(id: String, token: String) async throws -> ChatPoll {
        try await client.get(APIEndpoint(method: .get, path: "/polls/\(id)"), bearerToken: token)
    }
    public func vote(id: String, optionIDs: [String], token: String) async throws {
        struct Vote: Encodable, Sendable { let option_ids: [String] }
        try await client.postNoResponse(APIEndpoint(method: .post, path: "/polls/\(id)/vote"), body: Vote(option_ids: optionIDs), bearerToken: token)
    }
    public func clear(id: String, token: String) async throws {
        try await client.deleteNoResponse(APIEndpoint(method: .delete, path: "/polls/\(id)/vote"), bearerToken: token)
    }
    public func close(id: String, token: String) async throws {
        try await client.deleteNoResponse(APIEndpoint(method: .delete, path: "/polls/\(id)"), bearerToken: token)
    }
    public func runtime() async throws -> MessageRuntimeSettings {
        try await SettingsAPIClient(apiClient: client).fetchGeneralSettings().messageRuntime
    }
}
