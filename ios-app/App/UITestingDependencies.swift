#if DEBUG
import Foundation
import RedCodeCore
import RedCodeFeatures
import RedCodeNetworking
import RedCodeStorage
#if canImport(UIKit)
import UIKit
#endif

@MainActor
extension AppDependencies {
    static func uiTestingAuthFixture() -> AppDependencies {
        let autoAgree = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_AUTH_AUTO_AGREE"] == "1"
        UserDefaults.standard.set(autoAgree, forKey: "redcode-ios-user-agreed-to-terms")
        let user = AuthUser(
            id: "ui-user",
            username: "uitest",
            nickname: "UI 测试用户"
        )
        let session = AuthSession(token: "ui-test-token", refreshToken: "ui-test-refresh", user: user)
        return makeUITestingDependencies(user: user, session: nil, authAPI: UITestingAuthAPIService(session: session))
    }

    static func uiTestingChatFixture() -> AppDependencies {
        let user = AuthUser(
            id: "ui-user",
            username: "uitest",
            nickname: "UI 测试用户"
        )
        let session = AuthSession(token: "ui-test-token", refreshToken: "ui-test-refresh", user: user)
        let environment = ProcessInfo.processInfo.environment
        let refreshStatus = environment["RED_CODE_UI_TESTING_REFRESH_STATUS"].flatMap(Int.init)
        let dependencies = makeUITestingDependencies(
            user: user,
            session: session,
            authAPI: UITestingAuthAPIService(session: session, refreshFailureStatus: refreshStatus)
        )
        // 011 T043：模拟“使用中被动退出”（封禁 / 被踢 / 删号）：延时后走真实的令牌恢复路径，
        // 刷新按上面的状态码被拒 → `AuthController.endSession(reason:)` → 回登录页。
        if let delay = environment["RED_CODE_UI_TESTING_SESSION_END_AFTER"].flatMap(Double.init) {
            let authController = dependencies.authController
            Task { @MainActor in
                try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
                _ = await authController.recoverAccessToken(after: nil)
            }
        }
        return dependencies
    }

    private static func makeUITestingDependencies(
        user: AuthUser,
        session: AuthSession?,
        authAPI: UITestingAuthAPIService
    ) -> AppDependencies {
        let chatAPIService = UITestingChatAPIService(currentUser: user)
        do {
            let dependencies = AppDependencies(
                database: try RedCodeDatabase.makeDatabase(inMemory: true),
                authController: AuthController(
                    api: authAPI,
                    sessionStore: UITestingAuthSessionStore(session: session)
                ),
                chatAPIService: chatAPIService,
                settingsAPIService: UITestingSettingsAPIService(),
                friendAPIService: ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_RELATION"] == "1"
                    ? UITestingRelationFriendAPIService(currentUser: user) as any FriendAPIService
                    : UITestingFriendAPIService(currentUser: user),
                entitlementsAPIService: UITestingRedeemFixture.shared,
                webSocketService: UITestingChatWebSocketService()
            )
            // 023：兑换码走本地替身（不连任何服务端），按码选择成功或各类失败。
            dependencies.redeemCodeAPI = UITestingRedeemFixture.shared
            if ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_IMAGE"] == "1" {
                UITestingFixtureImage.prepare()
            }
            // 草稿与撤销会话：每次启动用干净的草稿存储，撤销走本地替身（不连真实服务端）。
            let draftSuite = "redcode.uitest.chat-drafts"
            UserDefaults().removePersistentDomain(forName: draftSuite)
            dependencies.chatDrafts = ChatDraftStore(defaults: UserDefaults(suiteName: draftSuite) ?? .standard)
            // 审查发现 11：`RED_CODE_UI_TESTING_REVOKE_DELAY=<秒>` 让撤销变慢，验证退出中的进度与防重复点。
            let revokeDelay = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_REVOKE_DELAY"].flatMap(Double.init) ?? 0
            dependencies.sessionRevoker = CurrentDeviceSessionRevoker(
                api: UITestingSecurityAPIService(delay: revokeDelay),
                timeout: max(1, revokeDelay + 1)
            )
            return dependencies
        } catch {
            fatalError("初始化 iOS UI test fixture 失败: \(error)")
        }
    }
}

/// UI 测试用通用设置替身：直装渠道默认启用“我的订阅”，App Store 渠道关闭，不访问真实网络。
private struct UITestingSettingsAPIService: SettingsAPIService {
    func fetchGeneralSettings() async throws -> GeneralSettings {
        GeneralSettings(
            appName: "Chatly",
            subscriptionEntryChannels: [
                "ios_appstore": false,
                "ios_direct": true,
            ]
        )
    }

    func fetchAppName() async throws -> String { "Chatly" }

    func fetchDocument(_ kind: SettingsDocumentKind) async throws -> DocumentContent {
        DocumentContent(title: kind.rawValue, content: "")
    }

    func submitFeedback(token: String, content: String, contact: String?) async throws -> SubmitFeedbackResponse {
        SubmitFeedbackResponse(success: true, message: "ok")
    }

    func checkLatestVersion(currentVersion: String, channel: String) async throws -> VersionCheckResult {
        VersionCheckResult(
            latestVersion: currentVersion,
            hasUpdate: false,
            forceUpdate: false,
            releaseNotes: nil,
            downloadURL: nil,
            appStoreURL: nil,
            versionID: nil
        )
    }

    func fetchVersionDownloadURL(id: String, expiresInSeconds: Int) async throws -> String {
        ""
    }
}

/// 023 兑换码夹具：权益与兑换共用一份内存状态。
/// - `RED_CODE_UI_TESTING_PLANS=1`：启动时已有一个 20 天后到期的“中文客户套餐”；
/// - 兑换码（规范化后）：`OK…` 成功 30 天（已有时顺延）、`PERM…` 长期；`E<错误码>…` 按合同错误码失败
///   （`E42901` 带 `Retry-After: 300`，`E40930` 带 `starts_at`）；`E404…` 模拟服务端没有该接口；`NET…` 模拟断网。
final class UITestingRedeemFixture: RedeemCodeAPIService, EntitlementsAPIService, @unchecked Sendable {
    static let shared = UITestingRedeemFixture()

    private let lock = NSLock()
    private var plans: [EntitlementPlan]

    private init() {
        if ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_PLANS"] == "1" {
            plans = [EntitlementPlan(code: "zh_customer", name: "中文客户套餐", expiresAt: Date().addingTimeInterval(20 * 86_400))]
        } else {
            plans = []
        }
    }

    func fetchEntitlements(token: String) async throws -> AccountEntitlements {
        let current = lock.withLock { plans }
        return AccountEntitlements(version: "ui-\(current.count)", plans: current)
    }

    func redeem(code: String, token: String) async throws -> RedeemCodeResult {
        try await Task.sleep(nanoseconds: 300_000_000)
        let code = RedeemCode.normalize(code)
        if code.hasPrefix("NET") { throw NetworkFailure(kind: .offline, message: "offline") }
        if code.hasPrefix("E404") && !code.hasPrefix("E4043") { throw NetworkFailure.http(statusCode: 404, message: "HTTP 404") }
        if code.hasPrefix("E"), let serverCode = Int(code.dropFirst().prefix(5)) {
            let status = serverCode / 100
            var payload: JSONValue? = .object(["code": .number(Double(serverCode))])
            if serverCode == 40930 {
                payload = .object(["code": .number(40930), "starts_at": .string("2027-01-01T08:00:00Z")])
            }
            throw NetworkFailure.http(
                statusCode: status,
                message: "HTTP \(status)",
                serverCode: serverCode,
                retryAfterSeconds: serverCode == 42901 ? 300 : nil,
                errorPayload: payload
            )
        }
        let permanent = code.hasPrefix("PERM")
        guard permanent || code.hasPrefix("OK") else {
            throw NetworkFailure.http(statusCode: 404, message: "HTTP 404", serverCode: 40430)
        }
        return lock.withLock {
            let existing = plans.first { $0.code == "zh_customer" }
            let extended = existing?.expiresAt != nil && !permanent
            let base = extended ? existing!.expiresAt! : Date()
            let expiresAt: Date? = permanent ? nil : base.addingTimeInterval(30 * 86_400)
            plans.removeAll { $0.code == "zh_customer" }
            plans.append(EntitlementPlan(code: "zh_customer", name: "中文客户套餐", expiresAt: expiresAt))
            return RedeemCodeResult(
                plan: RedeemedPlan(code: "zh_customer", name: "中文客户套餐"),
                durationDays: permanent ? nil : 30,
                expiresAt: expiresAt,
                permanent: permanent,
                extended: extended
            )
        }
    }
}

/// 011 T052：媒体预览夹具图片（纯色 PNG），启动时写入附件缓存。
enum UITestingFixtureImage {
    static let objectKey = "messages/ui-room/fixture-photo.png"

    static func prepare() {
        #if canImport(UIKit)
        let renderer = UIGraphicsImageRenderer(size: CGSize(width: 240, height: 160))
        let data = renderer.pngData { context in
            UIColor.systemTeal.setFill()
            context.fill(CGRect(x: 0, y: 0, width: 240, height: 160))
        }
        let semaphore = DispatchSemaphore(value: 0)
        Task.detached {
            _ = try? await AttachmentFileCache().save(objectKey: objectKey, data: data, suggestedExtension: "png", mimeType: "image/png")
            semaphore.signal()
        }
        semaphore.wait()
        #endif
    }
}

/// 夹具的账号安全接口：退出登录时“撤销本机会话”立即返回当前设备并成功。
private struct UITestingSecurityAPIService: AccountSecurityAPIService {
    var delay: TimeInterval = 0

    func listAuthDevices(token: String) async throws -> [AuthDeviceInfo] {
        if delay > 0 { try await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000)) }
        return [AuthDeviceInfo(deviceID: "ui-device", isCurrent: true)]
    }
    func revokeAuthDevice(token: String, deviceID: String) async throws {}
    func loginHistory(token: String, userID: String, limit: Int) async throws -> [LoginHistoryRecord] { [] }
    func listBlockedUsers(token: String, limit: Int) async throws -> [BlockedUserInfo] { [] }
    func unblockUser(token: String, userID: String) async throws {}
    func deactivateAccount(token: String) async throws -> String { "" }
}

private actor UITestingAuthSessionStore: AuthSessionStore {
    private var session: AuthSession?

    init(session: AuthSession?) {
        self.session = session
    }

    func save(_ session: AuthSession) async throws {
        self.session = session
    }

    func read() async throws -> AuthSession? {
        session
    }

    func updateUser(_ user: AuthUser) async throws {
        guard let current = session else {
            return
        }
        session = AuthSession(token: current.token, refreshToken: current.refreshToken, user: user)
    }

    func clear() async throws {
        session = nil
    }
}

private struct UITestingAuthAPIService: AuthAPIService {
    let session: AuthSession
    /// 非 nil 时刷新接口按该 HTTP 状态码被拒（模拟封禁 403、令牌失效 401、账号删除 404）。
    var refreshFailureStatus: Int?

    func register(username: String, password: String, nickname: String?) async throws -> AuthUser {
        AuthUser(id: "ui-user", username: username, nickname: nickname)
    }

    func login(username: String, password: String) async throws -> AuthSession {
        session
    }

    func currentUser(token: String) async throws -> AuthUser {
        session.user
    }

    func refresh(refreshToken: String) async throws -> AuthSession {
        if let status = refreshFailureStatus {
            throw NetworkFailure.http(statusCode: status, message: "ui-test refresh rejected")
        }
        return session
    }

    func updateProfile(
        token: String,
        nickname: String?,
        avatarURL: String?,
        avatarObjectKey: String?
    ) async throws -> AuthUser {
        AuthUser(
            id: session.user.id,
            username: session.user.username,
            email: session.user.email,
            nickname: nickname ?? session.user.nickname,
            avatarURL: avatarURL ?? session.user.avatarURL,
            avatarObjectKey: avatarObjectKey ?? session.user.avatarObjectKey,
            localAvatarPath: session.user.localAvatarPath,
            status: session.user.status
        )
    }

    func changePassword(token: String, oldPassword: String, newPassword: String) async throws {}

    func resetPasswordWithSMS(
        token: String,
        phone: String,
        code: String,
        newPassword: String
    ) async throws -> ResetPasswordWithSMSResponse {
        ResetPasswordWithSMSResponse(success: true, message: "密码已重置，请使用新密码登录")
    }
}

private actor UITestingChatAPIService: ChatAPIService {
    private let currentUser: AuthUser
    private let roomID = "ui-room"
    private var sentMessageIndex = 0
    private var messages: [ChatMessage]

    init(currentUser: AuthUser) {
        self.currentUser = currentUser
        // 011 T046：`RED_CODE_UI_TESTING_HISTORY=<n>` 在夹具消息前补 n 条较早的消息，时间线可上翻。
        let historyCount = Int(ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_HISTORY"] ?? "") ?? 0
        let history = (0..<historyCount).map { index in
            ChatMessage(
                id: "ui-history-\(index)",
                roomID: "ui-room",
                senderID: index.isMultiple(of: 3) ? currentUser.id : "alice",
                senderName: index.isMultiple(of: 3) ? currentUser.displayName : "Alice 测试",
                content: "历史消息 \(index + 1)",
                timestamp: Date(timeIntervalSince1970: 1_699_990_000 + Double(index) * 60)
            )
        }
        let fixture = ProcessInfo.processInfo.environment
        // 011 T052：`RED_CODE_UI_TESTING_EMPTY_ROOM=1` 会话没有任何消息（空会话卡片）。
        guard fixture["RED_CODE_UI_TESTING_EMPTY_ROOM"] != "1" else {
            messages = []
            return
        }
        // 011 T052：`RED_CODE_UI_TESTING_IMAGE=1` 追加一条 Alice 发来的图片（图片预先写入本机附件缓存，不走下载）。
        var imageMessages: [ChatMessage] = []
        if fixture["RED_CODE_UI_TESTING_IMAGE"] == "1" {
            let attachment = ChatMessageAttachment(
                key: UITestingFixtureImage.objectKey, name: "fixture.png", mimeType: "image/png", width: 240, height: 160
            )
            imageMessages = [ChatMessage(
                id: "ui-image-1",
                roomID: "ui-room",
                senderID: "alice",
                senderName: "Alice 测试",
                content: "",
                messageType: .image,
                timestamp: Date(timeIntervalSince1970: 1_700_000_120),
                // 审查发现 7：`RED_CODE_UI_TESTING_ALBUM=1` 时这条是 3 张图的相册。
                parts: (0..<(fixture["RED_CODE_UI_TESTING_ALBUM"] == "1" ? 3 : 1)).map {
                    ChatMessagePart(position: $0, partType: .image, attachment: attachment)
                },
                attachments: [attachment]
            )]
        }
        messages = history + [
            ChatMessage(
                id: "ui-message-1",
                roomID: roomID,
                senderID: "alice",
                senderName: "Alice 测试",
                content: "你好，iOS UI test",
                timestamp: Date(timeIntervalSince1970: 1_700_000_000),
                reactions: [
                    MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: false),
                ]
            ),
            ChatMessage(
                id: "ui-message-2",
                roomID: roomID,
                senderID: currentUser.id,
                senderName: currentUser.displayName,
                content: "这是本机 Simulator 聊天夹具",
                timestamp: Date(timeIntervalSince1970: 1_700_000_060)
            ),
        ] + imageMessages
    }

    func fetchChats(token: String) async throws -> [ChatSummary] {
        [
            ChatSummary(
                roomID: roomID,
                displayName: "Alice 测试",
                roomType: .privateChat,
                unreadCount: 1,
                lastMessageID: messages.last?.id,
                lastMessagePreview: messages.last?.content ?? "",
                lastMessageAt: messages.last?.timestamp,
                friendUserID: "alice"
            ),
        ]
    }

    func loadMessages(
        roomID: String,
        token: String,
        limit: Int,
        beforeID: String?,
        sinceID: String?
    ) async throws -> [ChatMessage] {
        messages.filter { $0.roomID == roomID }
    }

    func sendTextMessage(
        roomID: String,
        content: String,
        quotedMessageID: String?,
        token: String
    ) async throws -> ChatMessage {
        sentMessageIndex += 1
        let quotedMessage = quotedMessageID.flatMap { id in
            messages.first(where: { $0.id == id })?.asQuoteForUITesting
        }
        let message = ChatMessage(
            id: "ui-sent-\(sentMessageIndex)",
            roomID: roomID,
            senderID: currentUser.id,
            senderName: currentUser.displayName,
            content: content,
            timestamp: Date(),
            quotedMessage: quotedMessage
        )
        messages.append(message)
        return message
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}

    func deleteChat(roomID: String, token: String) async throws {}

    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        guard let index = messages.firstIndex(where: { $0.id == messageID }) else {
            return ChatMessage(
                id: messageID,
                roomID: roomID,
                senderID: currentUser.id,
                senderName: currentUser.displayName,
                content: "",
                status: .deleted,
                timestamp: Date(),
                isDeleted: true
            )
        }
        let deleted = messages[index].deletingForUITesting()
        messages[index] = deleted
        return deleted
    }

    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}

    func addMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        [MessageReactionSummary(reactionKey: reactionKey, count: 2, hasSelf: true)]
    }

    func removeMessageReaction(
        roomID: String,
        messageID: String,
        reactionKey: String,
        token: String
    ) async throws -> [MessageReactionSummary] {
        [MessageReactionSummary(reactionKey: reactionKey, count: 1, hasSelf: false)]
    }

    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] {
        [MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: false)]
    }

    /// 011 T047：全局搜索“消息”段的服务端搜索：夹具返回空结果（消息命中走本机索引）。
    func searchMessages(
        query: String,
        roomID: String?,
        messageType: ChatMessageType?,
        limit: Int,
        offset: Int,
        token: String
    ) async throws -> ChatMessageSearchResponse {
        ChatMessageSearchResponse(
            results: [],
            stats: ChatMessageSearchStats(totalResults: 0, searchTimeMilliseconds: 0, query: query),
            hasMore: false
        )
    }
}

/// 好友申请是否已“到达”：未设置 `RED_CODE_UI_TESTING_FRIEND_REQUEST_AFTER` 时始终可见（保持原夹具行为）。
private actor UITestingFriendRequestSignal {
    static let shared = UITestingFriendRequestSignal()
    private(set) var isVisible = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_FRIEND_REQUEST_AFTER"] == nil

    func reveal() { isVisible = true }
}

private actor UITestingFriendAPIService: FriendAPIService {
    private let currentUser: AuthUser
    private let friend = AuthUser(id: "alice", username: "alice", nickname: "Alice 测试")

    init(currentUser: AuthUser) {
        self.currentUser = currentUser
    }

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] {
        let trimmed = keyword.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return [] }
        // 011 T047：全局搜索“@用户名”段；含 bob 时返回非好友（点击打开资料页）。
        if trimmed.lowercased().contains("bob") {
            return [AuthUser(id: "bob-ui", username: "bob_ui", nickname: "Bob 陌生人")]
        }
        return "alice".contains(trimmed.lowercased()) ? [friend] : []
    }

    func fetchFriends(token: String) async throws -> [FriendInfo] {
        [FriendInfo(id: "ui-friendship-1", user: friend, createdAt: Date(timeIntervalSince1970: 1_700_000_000))]
    }

    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        FriendRequestInfo(
            id: "ui-request-outgoing",
            requester: currentUser,
            addressee: friend,
            status: .pending,
            message: message,
            createdAt: Date(timeIntervalSince1970: 1_700_000_000)
        )
    }

    /// 011 T038：`RED_CODE_UI_TESTING_FRIEND_REQUEST_HISTORY=1` 时另带已处理的历史申请（今天 / 昨天 / 跨年），
    /// 并记住本次同意 / 拒绝的结果，重新拉取时不回退成待处理。
    private let includesHistory = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_FRIEND_REQUEST_HISTORY"] == "1"
    private var responses: [String: (status: FriendRequestStatus, at: Date)] = [:]

    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] {
        let now = Date()
        // 011 T038 审查第 8 条：“今天 / 昨天”按本地日期的固定时刻构造，不用固定秒数偏移，
        // 避免 00:00–00:03 运行或夏令时切换日跨日。今天 = 当天 12:00（未到 12:00 时用 00:01，必要时略晚于现在，
        // 未来时间仍按今天显示）；昨天 = 昨天 12:00。
        let calendar = FriendRequestDates.calendar()
        let startOfToday = calendar.startOfDay(for: now)
        let todayNoon = calendar.date(bySettingHour: 12, minute: 0, second: 0, of: startOfToday) ?? startOfToday
        let todayBase = now >= todayNoon ? todayNoon : startOfToday.addingTimeInterval(60)
        let yesterdayStart = calendar.date(byAdding: .day, value: -1, to: startOfToday) ?? startOfToday
        let yesterdayNoon = calendar.date(bySettingHour: 12, minute: 0, second: 0, of: yesterdayStart) ?? yesterdayStart
        let longAgo = calendar.date(byAdding: .day, value: -400, to: todayNoon) ?? todayNoon
        if direction == "outgoing" {
            guard includesHistory else { return [] }
            return [
                FriendRequestInfo(
                    id: "ui-history-out-accepted", requester: currentUser,
                    addressee: AuthUser(id: "dora-ui", username: "dora_ui", nickname: "Dora 发出"),
                    status: .accepted, message: "Hola Dora", createdAt: longAgo,
                    respondedAt: todayBase
                ),
            ]
        }
        guard direction == "incoming", await UITestingFriendRequestSignal.shared.isVisible else {
            return []
        }
        var items = [
            FriendRequestInfo(
                id: "ui-request-incoming",
                requester: friend,
                addressee: currentUser,
                status: responses["ui-request-incoming"]?.status ?? .pending,
                message: "我是 Alice",
                createdAt: Date(timeIntervalSince1970: 1_700_000_000),
                respondedAt: responses["ui-request-incoming"]?.at,
                isIncoming: true
            ),
        ]
        if includesHistory {
            let history: [(String, String, FriendRequestStatus, Date)] = [
                ("ui-history-today-accepted", "Carla 今天通过", .accepted, todayBase.addingTimeInterval(30)),
                ("ui-history-today-declined", "Eva 今天拒绝", .declined, todayBase),
                ("ui-history-yesterday-accepted", "Gus 昨天通过", .accepted, yesterdayNoon),
                ("ui-history-old-accepted", "Hugo 去年通过", .accepted, longAgo),
            ]
            items += history.map { id, name, status, respondedAt in
                FriendRequestInfo(
                    id: id, requester: AuthUser(id: "\(id)-user", username: "\(id)-user", nickname: name),
                    addressee: currentUser, status: status, message: "Hola",
                    createdAt: longAgo.addingTimeInterval(-3_600), respondedAt: respondedAt,
                    isIncoming: true
                )
            }
        }
        // 服务端按 `status` 过滤（角标只拉待处理）。
        if let status { return items.filter { $0.status.rawValue == status } }
        return items
    }

    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        let status: FriendRequestStatus = action == .accept ? .accepted : .declined
        let respondedAt = Date()
        responses[requestID] = (status, respondedAt)
        return FriendRequestInfo(
            id: requestID,
            requester: friend,
            addressee: currentUser,
            status: status,
            createdAt: Date(timeIntervalSince1970: 1_700_000_000),
            respondedAt: respondedAt,
            isIncoming: true
        )
    }

    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        EnsurePrivateChatResult(
            roomID: "ui-room",
            roomName: "Alice 测试",
            friendID: friendUserID,
            friendName: "Alice 测试"
        )
    }

    func deleteFriend(friendUserID: String, token: String) async throws {}
}

/// 2026-12-01 iOS 审查 M2 / M3：`RED_CODE_UI_TESTING_RELATION=1` 时好友接口另带名片 / 拉黑 / 黑名单查询。
/// `RED_CODE_UI_TESTING_PEER_BLOCKED=<用户 ID,…>` 预置黑名单；`RED_CODE_UI_TESTING_BLOCK_FAILS=1` 时拉黑 / 解除返回 500。
private actor UITestingRelationFriendAPIService: FriendAPIService, FriendRelationAPIService, UserPrivacyAPIService,
    BlockedUserLookupService {
    private let base: UITestingFriendAPIService
    private var blocked: Set<String>
    private let failsBlocking: Bool

    init(currentUser: AuthUser) {
        base = UITestingFriendAPIService(currentUser: currentUser)
        let environment = ProcessInfo.processInfo.environment
        blocked = Set((environment["RED_CODE_UI_TESTING_PEER_BLOCKED"] ?? "").split(separator: ",").map(String.init))
        failsBlocking = environment["RED_CODE_UI_TESTING_BLOCK_FAILS"] == "1"
    }

    private func serverError() -> NetworkFailure {
        NetworkFailure(kind: .server, message: "ui-test block failure", statusCode: 500)
    }

    func searchUsers(keyword: String, limit: Int, token: String) async throws -> [AuthUser] {
        try await base.searchUsers(keyword: keyword, limit: limit, token: token)
    }
    func fetchFriends(token: String) async throws -> [FriendInfo] { try await base.fetchFriends(token: token) }
    func sendFriendRequest(targetUserID: String, message: String?, token: String) async throws -> FriendRequestInfo {
        try await base.sendFriendRequest(targetUserID: targetUserID, message: message, token: token)
    }
    func fetchFriendRequests(direction: String?, status: String?, token: String) async throws -> [FriendRequestInfo] {
        try await base.fetchFriendRequests(direction: direction, status: status, token: token)
    }
    func respondFriendRequest(requestID: String, action: FriendRequestAction, token: String) async throws -> FriendRequestInfo {
        try await base.respondFriendRequest(requestID: requestID, action: action, token: token)
    }
    func ensurePrivateChat(friendUserID: String, token: String) async throws -> EnsurePrivateChatResult {
        try await base.ensurePrivateChat(friendUserID: friendUserID, token: token)
    }
    func deleteFriend(friendUserID: String, token: String) async throws {}

    func fetchUserCard(userID: String, token: String) async throws -> UserCard {
        UserCard(id: userID, nickname: "Alice 测试", username: userID, isFriend: userID == "alice")
    }
    func updateFriendRemark(friendUserID: String, remark: String?, token: String) async throws -> UpdateFriendRemarkResult {
        UpdateFriendRemarkResult(remark: remark)
    }
    func withdrawFriendRequest(requestID: String, token: String) async throws -> FriendRequestInfo {
        throw serverError()
    }
    func blockUser(userID: String, token: String) async throws {
        if failsBlocking { throw serverError() }
        blocked.insert(userID)
    }

    func fetchUserDetail(userID: String, token: String) async throws -> AuthUser {
        AuthUser(id: userID, username: userID, nickname: "Alice 测试")
    }
    func unblockUser(userID: String, token: String) async throws {
        if failsBlocking { throw serverError() }
        blocked.remove(userID)
    }

    func isUserBlocked(userID: String, token: String) async throws -> Bool { blocked.contains(userID) }
}

private actor UITestingChatWebSocketService: ChatWebSocketService {
    private var desiredRooms: Set<String> = []
    private var subscribedRooms: Set<String> = []
    private var continuation: AsyncStream<WebSocketServerEvent>.Continuation?
    /// 011 T046：`RED_CODE_UI_TESTING_WS_STATUS=connecting` 时一直未鉴权（3 秒后显示“连接中…”）。
    private let status: WebSocketConnectionStatus = {
        ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_WS_STATUS"].flatMap(WebSocketConnectionStatus.init(rawValue:))
            ?? .authenticated
    }()
    /// 011 T046：`RED_CODE_UI_TESTING_INCOMING=<延迟秒>,<条数>` 订阅后延迟推送别人的新消息。
    private var didScheduleIncoming = false

    private func scheduleIncomingIfNeeded() {
        guard !didScheduleIncoming,
              let spec = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_INCOMING"] else { return }
        didScheduleIncoming = true
        let parts = spec.split(separator: ",").compactMap { Double($0) }
        let delay = parts.first ?? 8
        let count = parts.count > 1 ? Int(parts[1]) : 3
        Task {
            try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
            for index in 0..<count {
                self.emit(WebSocketServerEvent(type: "message", fields: [
                    "id": .string("ui-incoming-\(index)"),
                    "room_id": .string("ui-room"),
                    "sender_id": .string("alice"),
                    "sender_nickname": .string("Alice 测试"),
                    "content": .string("新消息 \(index + 1)"),
                    "created_at": .string(ISO8601DateFormatter().string(from: Date())),
                ]))
                try? await Task.sleep(nanoseconds: 300_000_000)
            }
        }
    }

    private func emit(_ event: WebSocketServerEvent) {
        continuation?.yield(event)
    }

    func connect(accessToken: String?) async throws {}

    func disconnect() async {
        desiredRooms.removeAll()
        subscribedRooms.removeAll()
        continuation?.finish()
        continuation = nil
    }

    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {
        let normalized = Set(roomIDs.map { $0.trimmingCharacters(in: .whitespacesAndNewlines) }.filter { !$0.isEmpty })
        if pruneMissing {
            desiredRooms = normalized
        } else {
            desiredRooms.formUnion(normalized)
        }
        subscribedRooms = desiredRooms
    }

    func eventStream() async -> AsyncStream<WebSocketServerEvent> {
        let stream = AsyncStream { continuation in
            self.continuation = continuation
        }
        // 011 T043：`RED_CODE_UI_TESTING_FRIEND_REQUEST_AFTER=N` 秒后出现一条新的好友申请并推送
        // `friend_request_update`（验证前台实时刷新联系人 Tab 角标与申请列表）。
        if let delay = ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_FRIEND_REQUEST_AFTER"].flatMap(Double.init) {
            Task {
                try? await Task.sleep(nanoseconds: UInt64(delay * 1_000_000_000))
                await UITestingFriendRequestSignal.shared.reveal()
                await self.emit(WebSocketServerEvent(type: "friend_request_update", fields: ["pending_count": .number(1)]))
            }
        }
        scheduleIncomingIfNeeded()
        return stream
    }

    func snapshot() async -> WebSocketClientSnapshot {
        WebSocketClientSnapshot(
            status: status,
            connectionID: "ui-test-ws",
            desiredRooms: desiredRooms,
            subscribedRooms: subscribedRooms
        )
    }
}

private extension ChatMessage {
    var asQuoteForUITesting: ChatMessageQuote {
        ChatMessageQuote(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            timestamp: timestamp,
            isDeleted: isDeleted,
            parts: parts
        )
    }

    func deletingForUITesting() -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: "",
            messageType: messageType,
            status: .deleted,
            timestamp: timestamp,
            isDeleted: true,
            isPinned: false,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: attachments,
            reactions: reactions
        )
    }
}
#endif
