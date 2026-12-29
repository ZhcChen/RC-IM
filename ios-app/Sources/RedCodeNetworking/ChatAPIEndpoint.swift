import Foundation

public enum ChatAPIEndpoint: Sendable {
    public static let chats = APIEndpoint(method: .get, path: "/chats")

    public static func deleteChat(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/chats/\(roomID)")
    }

    public static func messages(
        roomID: String,
        limit: Int = 50,
        beforeID: String? = nil,
        sinceID: String? = nil,
        aroundID: String? = nil
    ) -> APIEndpoint {
        var queryItems = [
            URLQueryItem(name: "limit", value: String(limit)),
        ]
        // around_id 与 before_id/since_id 互斥（服务端 400）：带上 around_id 时忽略另两个游标。
        if let aroundID, !aroundID.isEmpty {
            queryItems.append(URLQueryItem(name: "around_id", value: aroundID))
            return APIEndpoint(method: .get, path: "/rooms/\(roomID)/messages", queryItems: queryItems)
        }
        if let beforeID, !beforeID.isEmpty {
            queryItems.append(URLQueryItem(name: "before_id", value: beforeID))
        }
        if let sinceID, !sinceID.isEmpty {
            queryItems.append(URLQueryItem(name: "since_id", value: sinceID))
        }
        return APIEndpoint(
            method: .get,
            path: "/rooms/\(roomID)/messages",
            queryItems: queryItems
        )
    }

    /// 017：按序号增量同步（`after_seq` 与旧游标互斥，这里只带 `after_seq` 与 `limit`）。
    public static func syncMessages(roomID: String, afterSeq: Int64, limit: Int = 100) -> APIEndpoint {
        APIEndpoint(
            method: .get,
            path: "/rooms/\(roomID)/messages/sync",
            queryItems: [
                URLQueryItem(name: "after_seq", value: String(afterSeq)),
                URLQueryItem(name: "limit", value: String(limit)),
            ]
        )
    }

    public static func sendMessage(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages")
    }

    public static func markMessagesRead(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/read")
    }

    public static func deleteMessage(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/rooms/\(roomID)/messages/\(messageID)")
    }

    /// 本房间全部置顶消息（最近置顶在前，结构同消息列表）。
    public static func pinnedMessages(roomID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/rooms/\(roomID)/pinned-messages")
    }

    public static func pinMessage(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/\(messageID)/pin")
    }

    public static func unpinMessage(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .delete, path: "/rooms/\(roomID)/messages/\(messageID)/pin")
    }

    public static func messageReactions(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .get, path: "/rooms/\(roomID)/messages/\(messageID)/reactions")
    }

    public static func addMessageReaction(roomID: String, messageID: String) -> APIEndpoint {
        APIEndpoint(method: .post, path: "/rooms/\(roomID)/messages/\(messageID)/reactions")
    }

    public static func removeMessageReaction(roomID: String, messageID: String, reactionKey: String) -> APIEndpoint {
        APIEndpoint(
            method: .delete,
            path: "/rooms/\(roomID)/messages/\(messageID)/reactions",
            queryItems: [
                URLQueryItem(name: "reaction_key", value: reactionKey),
            ]
        )
    }

    public static func searchMessages(
        query: String,
        roomID: String? = nil,
        messageType: ChatMessageType? = nil,
        limit: Int = 50,
        offset: Int = 0
    ) -> APIEndpoint {
        var queryItems = [
            URLQueryItem(name: "query", value: query),
            URLQueryItem(name: "limit", value: String(limit)),
            URLQueryItem(name: "offset", value: String(max(0, offset))),
        ]
        if let roomID, !roomID.isEmpty {
            queryItems.append(URLQueryItem(name: "room_id", value: roomID))
        }
        if let messageType {
            queryItems.append(URLQueryItem(name: "message_type", value: messageType.rawValue))
        }
        return APIEndpoint(method: .get, path: "/messages/search", queryItems: queryItems)
    }
}
