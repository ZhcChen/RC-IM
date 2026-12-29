import Foundation

#if canImport(UserNotifications)
import UserNotifications
#endif

@MainActor
public protocol LocalNotificationScheduling: AnyObject {
    func requestAuthorization() async throws -> Bool
    func scheduleChatNotification(
        identifier: String,
        title: String,
        body: String,
        payload: PushNotificationPayload
    ) async throws
    func clearDeliveredNotifications() async
    /// 撤回已送达的聊天通知（015 FR-024）：`select` 从已送达列表里挑出要撤回的标识。
    func removeDeliveredChatNotifications(select: @escaping @MainActor ([DeliveredChatNotification]) -> [String]) async
}

public extension LocalNotificationScheduling {
    /// 旧实现 / 测试替身可不实现。
    func removeDeliveredChatNotifications(select: @escaping @MainActor ([DeliveredChatNotification]) -> [String]) async {}
}

/// 已送达的一条聊天通知（本地通知与 APNs 远程通知的 `userInfo` 都带 `room_id` / `message_id`）。
public struct DeliveredChatNotification: Equatable, Sendable {
    public let identifier: String
    public let roomID: String?
    public let messageID: String?
    public let deliveredAt: Date

    public init(identifier: String, roomID: String?, messageID: String?, deliveredAt: Date) {
        self.identifier = identifier
        self.roomID = roomID
        self.messageID = messageID
        self.deliveredAt = deliveredAt
    }

    public init(identifier: String, userInfo: [AnyHashable: Any], deliveredAt: Date) {
        func text(_ key: String) -> String? {
            guard let value = userInfo[key] else { return nil }
            let string = (value as? String) ?? String(describing: value)
            return string.isEmpty ? nil : string
        }
        self.init(identifier: identifier, roomID: text("room_id"), messageID: text("message_id"), deliveredAt: deliveredAt)
    }
}

/// 本人已读后撤回该会话已读部分的系统通知（015 FR-024）。
public enum ChatNotificationRetraction {
    /// 送达时间（本机时钟）与水位（服务端时钟）比较时的容差：本机时钟比服务端慢时，水位之后才到的消息
    /// 送达时间也可能早于水位，按送达时间判断只撤回明显早于水位的（独立复核 #6）。
    public static let deliveredClockSkewTolerance: TimeInterval = 30

    /// - 服务端给出未读为 0：撤回该会话全部通知；
    /// - 否则（含未读未知 nil，即本机估计）按水位：消息时间已知时不晚于水位的撤回；未知时按送达时间
    ///   （送达不早于消息创建），且要早于水位 `deliveredClockSkewTolerance` 以上；
    /// - 没有水位：不撤回（宁可多留，不误撤未读通知）。
    public static func identifiers(
        delivered: [DeliveredChatNotification],
        roomID: String,
        readUntil: Date?,
        unreadCount: Int?,
        messageTimes: [String: Date]
    ) -> [String] {
        let inRoom = delivered.filter { $0.roomID == roomID }
        if let unreadCount, unreadCount <= 0 { return inRoom.map(\.identifier) }
        guard let readUntil else { return [] }
        return inRoom.filter { notification in
            if let id = notification.messageID, let created = messageTimes[id] { return created <= readUntil }
            return notification.deliveredAt <= readUntil.addingTimeInterval(-deliveredClockSkewTolerance)
        }.map(\.identifier)
    }
}

#if canImport(UserNotifications)
public final class UserNotificationCenterScheduler: LocalNotificationScheduling {
    private let center: UNUserNotificationCenter

    public init(center: UNUserNotificationCenter = .current()) {
        self.center = center
    }

    public func requestAuthorization() async throws -> Bool {
        try await center.requestAuthorization(options: [.alert, .badge, .sound])
    }

    public func scheduleChatNotification(
        identifier: String,
        title: String,
        body: String,
        payload: PushNotificationPayload
    ) async throws {
        let content = UNMutableNotificationContent()
        content.title = title.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? RedCodeL10n.string("nav_chats") : title
        content.body = body.trimmingCharacters(in: .whitespacesAndNewlines)
        content.sound = .default
        content.userInfo = payload.dictionary

        let request = UNNotificationRequest(
            identifier: identifier.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                ? UUID().uuidString
                : identifier,
            content: content,
            trigger: nil
        )
        try await center.add(request)
    }

    public func clearDeliveredNotifications() async {
        center.removeAllDeliveredNotifications()
        center.removeAllPendingNotificationRequests()
    }

    public func removeDeliveredChatNotifications(select: @escaping @MainActor ([DeliveredChatNotification]) -> [String]) async {
        let delivered = await center.deliveredNotifications().map { notification in
            DeliveredChatNotification(
                identifier: notification.request.identifier,
                userInfo: notification.request.content.userInfo,
                deliveredAt: notification.date
            )
        }
        let identifiers = await select(delivered)
        guard !identifiers.isEmpty else { return }
        center.removeDeliveredNotifications(withIdentifiers: identifiers)
    }
}
#else
public final class UserNotificationCenterScheduler: LocalNotificationScheduling {
    public init() {}

    public func requestAuthorization() async throws -> Bool {
        false
    }

    public func scheduleChatNotification(
        identifier: String,
        title: String,
        body: String,
        payload: PushNotificationPayload
    ) async throws {}

    public func clearDeliveredNotifications() async {}
}
#endif
