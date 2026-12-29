import Foundation
import RedCodeCore

// 批次 P1：会话级操作（恢复归档会话 / 清空聊天记录）。
// 契约来自 api/src/routes.rs（`POST /chats/{room_id}/restore`、`DELETE /rooms/{room_id}/messages`）
// 与 Android `data/chat/ChatAPIEndpoint.kt`；置顶、通知设置沿用 `RoomAPIService`，归档沿用 `ChatAPIService.deleteChat`。

/// 会话通知模式，线上取值与服务端 `NotificationSetting` 一致：0 全部 / 1 仅提及 / 2 静音。
public enum ChatNotificationMode: Int, CaseIterable, Equatable, Sendable {
    case all = 0
    case mentionsOnly = 1
    case muted = 2

    public init(wireValue: Int) {
        self = ChatNotificationMode(rawValue: wireValue) ?? .all
    }

    public var wireValue: Int { rawValue }
}

public extension ChatSummary {
    var notificationMode: ChatNotificationMode {
        if isMuted { return .muted }
        return ChatNotificationMode(wireValue: notificationSettings)
    }
}

public enum ChatConversationEndpoint: Sendable {
    public static func restoreChat(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/chats/\(roomID)/restore")
    }

    public static func clearMessages(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/rooms/\(roomID)/messages")
    }
}

/// `DELETE /rooms/{room_id}/messages` 的响应。
public struct ClearRoomMessagesResult: Decodable, Equatable, Sendable {
    public let roomID: String
    public let deletedCount: Int

    public init(roomID: String, deletedCount: Int) {
        self.roomID = roomID
        self.deletedCount = deletedCount
    }

    private enum CodingKeys: String, CodingKey {
        case roomID = "room_id"
        case deletedCount = "deleted_count"
    }

    public init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        roomID = try container.decodeIfPresent(String.self, forKey: .roomID) ?? ""
        deletedCount = try container.decodeIfPresent(Int.self, forKey: .deletedCount) ?? 0
    }
}

public protocol ChatConversationAPIService: Sendable {
    func restoreChat(roomID: String, token: String) async throws
    func clearMessages(roomID: String, token: String) async throws -> ClearRoomMessagesResult
}

public struct ChatConversationAPIClient: ChatConversationAPIService {
    private let apiClient: APIClient

    public init(apiClient: APIClient) {
        self.apiClient = apiClient
    }

    public init(environment: RedCodeEnvironment) {
        self.apiClient = APIClient(environment: environment)
    }

    public func restoreChat(roomID: String, token: String) async throws {
        try await apiClient.postNoResponse(
            ChatConversationEndpoint.restoreChat(roomID: roomID),
            bearerToken: token
        )
    }

    public func clearMessages(roomID: String, token: String) async throws -> ClearRoomMessagesResult {
        try await apiClient.delete(
            ChatConversationEndpoint.clearMessages(roomID: roomID),
            bearerToken: token,
            as: ClearRoomMessagesResult.self
        )
    }
}
