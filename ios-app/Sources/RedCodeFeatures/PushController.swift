import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

public enum PushDeliveryChannel: String, Equatable, Sendable {
    case fcm
    case apns
}

@MainActor
public protocol ChatLocalNotificationService: AnyObject {
    func maybeShowChatMessage(_ message: ChatMessage, chat: ChatSummary?) async
    /// 本人已读（015 FR-024）：撤回该会话已读部分的系统通知。
    /// `unreadCount` 为服务端给出的剩余未读；nil 表示不知道（本机估计），只按水位撤回。
    func retractReadNotifications(roomID: String, readUntil: Date?, unreadCount: Int?, messageTimes: [String: Date]) async
}

public extension ChatLocalNotificationService {
    func retractReadNotifications(roomID: String, readUntil: Date?, unreadCount: Int?, messageTimes: [String: Date]) async {}
}

@MainActor
public final class NotificationNavigationController: ObservableObject {
    @Published public private(set) var pendingDestination: PushNavigationDestination?

    public init() {}

    public func receive(payload: PushNotificationPayload) {
        pendingDestination = PushNavigationDestination(payload: payload)
    }

    public func receive(userInfo: [AnyHashable: Any]) {
        receive(payload: PushNotificationPayload(userInfo: userInfo))
    }

    public func consumePendingDestination() -> PushNavigationDestination? {
        let destination = pendingDestination
        pendingDestination = nil
        return destination
    }

    public func clear() {
        pendingDestination = nil
    }
}

/// 本地通知（横幅）决策：显示或跳过及原因（原因字符串与桌面端 `notify skip reason=` 同一套命名）。
public enum ChatNotificationDecision: Equatable, Sendable {
    case show
    case skip(reason: String)

    /// App 在前台（active）：iOS 前台不弹系统横幅，由会话列表与未读数提示。
    public static let appForeground = "app-foreground"
    /// 「设置 → 通知」里的 App 内消息通知总开关已关闭。
    public static let notificationsDisabled = "notifications-disabled"
    public static let ownMessage = "own-message"
    public static let malformedEvent = "malformed-event"

    public var skipReason: String? {
        if case .skip(let reason) = self { return reason }
        return nil
    }
}

@MainActor
public final class PushController: ChatLocalNotificationService, ObservableObject {
    @Published public private(set) var notificationPermissionGranted = false
    @Published public private(set) var registeredIdentity: StoredPushDeviceIdentity?
    @Published public private(set) var isAppActive = true
    @Published public private(set) var lastErrorMessage: String?
    /// 本次进程内 APNs 注册或服务端登记失败过（011 T052 审计 E8）：回到前台时据此重试，成功后清除。
    /// 服务端明确拒绝（4xx、`success == false`）属永久性失败，不置位、不重试（审查发现 10）。
    public private(set) var registrationNeedsRetry = false
    /// 两次回前台重试的最小间隔（审查发现 10：下拉控制中心等 inactive→active 不能每次都重试）。
    public static let registrationRetryInterval: TimeInterval = 60
    /// 服务端登记请求进行中：期间再次触发的登记直接跳过（避免并发登记）。
    public private(set) var isRegistrationInFlight = false
    private var lastRegistrationRetryAt: Date?

    public let navigationController: NotificationNavigationController
    /// 当前账号的好友备注（userID -> 备注）；本地通知里的发送者名按 备注 > 昵称 > 账号（V23-30）。由应用层注入。
    public var friendRemarks: @MainActor () -> [String: String] = { [:] }

    private let authController: AuthController
    private let api: any PushAPIService
    private let identityStore: any PushDeviceIdentityStore
    private let localNotifications: any LocalNotificationScheduling
    private let preferences: any MinePreferencesStore

    public init(
        authController: AuthController,
        api: any PushAPIService,
        identityStore: any PushDeviceIdentityStore,
        localNotifications: any LocalNotificationScheduling = UserNotificationCenterScheduler(),
        navigationController: NotificationNavigationController = NotificationNavigationController(),
        preferences: any MinePreferencesStore = UserDefaultsMinePreferencesStore()
    ) {
        self.authController = authController
        self.api = api
        self.identityStore = identityStore
        self.localNotifications = localNotifications
        self.preferences = preferences
        self.navigationController = navigationController
    }

    public func restoreStoredIdentity() {
        registeredIdentity = try? identityStore.loadIdentity()
    }

    @discardableResult
    public func requestLocalNotificationPermission() async -> Bool {
        do {
            let granted = try await localNotifications.requestAuthorization()
            notificationPermissionGranted = granted
            AppLog.info("push", "permission request granted=\(granted)")
            await DiagnosticLogs.logNotificationSettings(reason: "permission-request")
            return granted
        } catch {
            AppLog.warn("push", "permission request failed", error: error)
            lastErrorMessage = RedCodeUserText.message(for: error)
            notificationPermissionGranted = false
            return false
        }
    }

    public func updateAppActiveState(_ isActive: Bool) {
        isAppActive = isActive
    }

    /// 回到前台时是否该重试推送注册：需要重试、没有登记在进行中、距上次重试已满最小间隔。
    /// 返回 true 时记下本次重试时间（调用方随即发起重试）。
    public func beginRegistrationRetryIfNeeded(now: Date = Date()) -> Bool {
        guard registrationNeedsRetry, !isRegistrationInFlight else { return false }
        if let last = lastRegistrationRetryAt, now.timeIntervalSince(last) < Self.registrationRetryInterval { return false }
        lastRegistrationRetryAt = now
        return true
    }

    /// 退出 / 切换账号时复位重试状态。
    public func resetRegistrationRetry() {
        registrationNeedsRetry = false
        lastRegistrationRetryAt = nil
    }

    /// 服务端登记失败是否值得重试：网络、超时、5xx、408 / 429 重试；其它 4xx 属永久性拒绝。
    static func isRetryableRegistrationFailure(_ error: Error) -> Bool {
        guard let failure = error as? NetworkFailure, let status = failure.statusCode else { return true }
        if status == 408 || status == 429 { return true }
        return !(400..<500).contains(status)
    }

    public func recordRemoteRegistrationFailure(_ message: String) {
        AppLog.warn("push", "apns registration failed message=\(message)")
        lastErrorMessage = message
        registrationNeedsRetry = true
    }

    public func registerFCMDeviceToken(_ token: String) async throws {
        try await registerDeviceToken(token, channel: .fcm)
    }

    public func registerAPNsDeviceToken(_ tokenData: Data) async throws {
        // 令牌本身不进日志，只记长度。
        AppLog.info("push", "apns token received bytes=\(tokenData.count)")
        try await registerDeviceToken(tokenData.hexEncodedString, channel: .apns)
    }

    public func registerDeviceToken(
        _ token: String,
        channel: PushDeliveryChannel
    ) async throws {
        guard let accessToken = authController.session?.token else {
            AppLog.warn("push", "register skipped channel=\(channel.rawValue) reason=not-logged-in")
            throw RedCodeError.authentication(RedCodeL10n.string("contacts_login_required"))
        }
        guard !isRegistrationInFlight else {
            AppLog.info("push", "register skipped channel=\(channel.rawValue) reason=in-flight")
            return
        }
        let deviceID = try identityStore.getOrCreateDeviceID()
        isRegistrationInFlight = true
        defer { isRegistrationInFlight = false }
        let response: RegisterPushDeviceResponse
        do {
            response = try await api.registerDevice(
                token: accessToken,
                deviceID: deviceID,
                deviceToken: token,
                platform: ClientPlatform.current.identifier,
                channel: channel.rawValue
            )
        } catch {
            AppLog.warn("push", "register failed channel=\(channel.rawValue) device=\(deviceID)", error: error)
            registrationNeedsRetry = Self.isRetryableRegistrationFailure(error)
            throw error
        }
        guard response.success else {
            // 服务端明确拒绝：重试也不会成功，不再在回前台时重试。
            AppLog.warn("push", "register rejected channel=\(channel.rawValue) device=\(deviceID) message=\(response.message)")
            registrationNeedsRetry = false
            throw RedCodeError.network(response.message)
        }
        try identityStore.saveRegisteredToken(token, channel: channel.rawValue)
        registeredIdentity = try identityStore.loadIdentity()
        AppLog.info("push", "register ok channel=\(channel.rawValue) device=\(deviceID)")
        lastErrorMessage = nil
        registrationNeedsRetry = false
    }

    public func unregisterCurrentDevice() async {
        guard let accessToken = authController.session?.token else {
            try? identityStore.clearRegisteredToken()
            registeredIdentity = try? identityStore.loadIdentity()
            return
        }

        do {
            guard let identity = try identityStore.loadIdentity() else {
                return
            }
            _ = try await api.unregisterDevice(token: accessToken, deviceID: identity.deviceID)
            try identityStore.clearRegisteredToken()
            registeredIdentity = try identityStore.loadIdentity()
            AppLog.info("push", "unregister ok device=\(identity.deviceID)")
            lastErrorMessage = nil
        } catch {
            AppLog.warn("push", "unregister failed", error: error)
            lastErrorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func handleNotificationUserInfo(_ userInfo: [AnyHashable: Any]) {
        navigationController.receive(userInfo: userInfo)
    }

    /// 收到远程推送 / 点开通知时的回调（017：推送唤醒后按序号追平；参数为推送所指房间，可能为空）。
    public var pushWakeHandler: (@MainActor (_ roomID: String?) -> Void)?

    public func handleNotificationPayload(_ payload: PushNotificationPayload) {
        navigationController.receive(payload: payload)
        pushWakeHandler?(payload.roomID)
    }

    /// 是否为这条实时消息弹本地通知（纯函数，便于测试与日志对照）。顺序与原有判断一致。
    public static func notificationDecision(
        message: ChatMessage,
        isAppActive: Bool,
        notificationsEnabled: Bool,
        currentUserID: String?
    ) -> ChatNotificationDecision {
        if isAppActive { return .skip(reason: ChatNotificationDecision.appForeground) }
        // “我的 > 设置”中的 App 内通知总开关；关闭后不再弹本地通知（系统权限另算）。
        if !notificationsEnabled { return .skip(reason: ChatNotificationDecision.notificationsDisabled) }
        if message.senderID == currentUserID { return .skip(reason: ChatNotificationDecision.ownMessage) }
        if message.roomID.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            return .skip(reason: ChatNotificationDecision.malformedEvent)
        }
        return .show
    }

    public func maybeShowChatMessage(_ message: ChatMessage, chat: ChatSummary?) async {
        let notificationPreferences = preferences.loadNotifications()
        let decision = Self.notificationDecision(
            message: message,
            isAppActive: isAppActive,
            notificationsEnabled: notificationPreferences.enabled,
            currentUserID: authController.session?.user.id
        )
        let ids = "room=\(LogFormat.id(message.roomID)) msg=\(LogFormat.id(message.id)) type=\(message.messageType.rawValue)"
        let mode = chat.map { "\($0.notificationMode)" } ?? "-"
        if let reason = decision.skipReason {
            AppLog.info("notify", "skip reason=\(reason) \(ids) mode=\(mode)")
            return
        }

        let senderName = GroupPolicy.friendAwareSenderName(
            senderID: message.senderID, rawName: message.senderName, remarks: friendRemarks()
        )
        let payload = PushNotificationPayload(
            type: .message,
            roomID: message.roomID,
            messageID: message.id,
            roomType: chat?.roomType,
            senderID: message.senderID,
            senderName: senderName,
            chatName: chat?.displayName
        )

        do {
            try await localNotifications.scheduleChatNotification(
                identifier: message.id,
                title: RedCodeUserText.notificationTitle(chatDisplayName: chat?.displayName, senderName: senderName),
                body: notificationPreferences.summaries ? Self.previewText(for: message) : Self.hiddenPreviewText,
                payload: payload
            )
            AppLog.info("notify", "shown \(ids) mode=\(mode) foreground=false preview=\(notificationPreferences.summaries)")
        } catch {
            AppLog.warn("notify", "schedule failed \(ids)", error: error)
            lastErrorMessage = RedCodeUserText.message(for: error)
        }
    }

    public func retractReadNotifications(roomID: String, readUntil: Date?, unreadCount: Int?, messageTimes: [String: Date]) async {
        await localNotifications.removeDeliveredChatNotifications { delivered in
            let ids = ChatNotificationRetraction.identifiers(
                delivered: delivered, roomID: roomID, readUntil: readUntil, unreadCount: unreadCount, messageTimes: messageTimes
            )
            AppLog.info("notify", "retract read room=\(LogFormat.id(roomID)) unread=\(unreadCount.map(String.init) ?? "-") removed=\(ids.count)")
            return ids
        }
    }

    public func clearNotificationState() async {
        resetRegistrationRetry()
        navigationController.clear()
        await localNotifications.clearDeliveredNotifications()
        try? identityStore.clearRegisteredToken()
        registeredIdentity = try? identityStore.loadIdentity()
        lastErrorMessage = nil
    }

    /// “消息摘要”关闭时通知只提示有新消息，不展示正文。
    static var hiddenPreviewText: String { RedCodeL10n.string("push_hidden_preview") }

    static func previewText(for message: ChatMessage) -> String {
        if message.encryptionMetadata != nil {
            return RedCodeL10n.string("push_encrypted_placeholder")
        }
        let content = message.content.trimmingCharacters(in: .whitespacesAndNewlines)
        if !content.isEmpty {
            return RedCodeUserText.localizedSummary(content)
        }
        if message.unsupportedPlaceholderIfNeeded != nil {
            return UnsupportedMessageText.bracketedPlaceholder
        }
        switch message.messageType {
        case .image:
            return "[\(RedCodeL10n.string("chat_type_image"))]"
        case .audio:
            return "[\(RedCodeL10n.string("chat_type_audio"))]"
        case .video:
            return "[\(RedCodeL10n.string("chat_type_video"))]"
        case .file:
            return "[\(RedCodeL10n.string("chat_type_file"))]"
        case .mixed:
            return "[\(RedCodeL10n.string("chat_type_message"))]"
        case .system:
            return "[\(RedCodeL10n.string("chat_type_system"))]"
        case .text:
            return RedCodeL10n.string("push_hidden_preview")
        case .unknown:
            return UnsupportedMessageText.bracketedPlaceholder
        }
    }
}

private extension Data {
    var hexEncodedString: String {
        map { String(format: "%02x", $0) }.joined()
    }
}
