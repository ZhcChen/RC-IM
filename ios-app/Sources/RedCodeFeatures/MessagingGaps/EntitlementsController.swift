import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

// 014 T027 / 019 FR-011：账号权益接入。
// 拉取时机：登录、WS 鉴权（含重连）、回到前台、收到 `entitlements_update`、到达 `next_change_at`。
// fail closed（T044）：只认本次进程里从服务端读到（或经 WS 推送）的权益，不从本机缓存恢复“已开通”
// （UserDefaults 可被手工修改，macOS 尤甚）；读取失败保留本进程内上次有效结果，越过 `next_change_at` 即按未开通处理并擦除。

/// 已删除消息的原文可见规则（纯逻辑，按权益与删除原因决定，019 FR-010～FR-012）。
public struct MessageRetentionPolicy: Equatable, Sendable {
    /// `msg.view_recalled`：撤回、为对方删除。
    public var viewRecalled: Bool
    /// `chat.peer_history_view`：对方清空、对方删除聊天、对方删好友。
    public var peerHistoryView: Bool

    /// 未开通：不显示任何已撤回原文（忽略本地缓存）。
    public static let hidden = MessageRetentionPolicy(viewRecalled: false, peerHistoryView: false)

    public init(viewRecalled: Bool, peerHistoryView: Bool) {
        self.viewRecalled = viewRecalled
        self.peerHistoryView = peerHistoryView
    }

    public init(_ entitlements: AccountEntitlements) {
        self.init(viewRecalled: entitlements.viewRecalled, peerHistoryView: entitlements.peerHistoryView)
    }

    /// 是否保留某类删除的原文。管理员撤回、删号清除、其他一律不保留；缺原因的旧数据按撤回处理。
    public func retains(_ reason: ChatMessageDeletedReason?) -> Bool {
        switch reason {
        case .recalled, nil: return viewRecalled
        case .deletedForBoth: return viewRecalled || peerHistoryView
        case .historyCleared: return peerHistoryView
        case .recalledByAdmin, .accountPurged, .other: return false
        }
    }

    /// 已删除消息是否按原文显示（只可复制、翻译）：有可显示内容、不是管理员撤回、权益覆盖该原因。
    public func showsOriginal(_ message: ChatMessage) -> Bool {
        guard message.isDeleted, !message.recalledByAdmin, message.deletedReason != .recalledByAdmin else { return false }
        guard message.hasRetainedContent else { return false }
        return retains(message.deletedReason)
    }

    /// 保留原文旁的标签；不按原文显示时为 nil。
    public func label(for message: ChatMessage) -> RetainedMessageLabel? {
        guard showsOriginal(message) else { return nil }
        switch message.deletedReason {
        case .deletedForBoth: return .peerDeletedChat
        case .historyCleared: return .peerClearedHistory
        default: return .recalled
        }
    }
}

/// 保留原文的标签文案（019 FR-011）。
public enum RetainedMessageLabel: String, Equatable, Sendable {
    /// 已撤回
    case recalled
    /// 对方已删除聊天记录
    case peerDeletedChat
    /// 对方已清空聊天记录
    case peerClearedHistory
    /// 对方已删除你
    case peerRemovedYou

    public var localizationKey: String {
        switch self {
        case .recalled: "v4_retained_recalled"
        case .peerDeletedChat: "v4_retained_peer_deleted_chat"
        case .peerClearedHistory: "v4_retained_peer_cleared_history"
        case .peerRemovedYou: "v4_retained_peer_removed_you"
        }
    }

    public var text: String { RedCodeL10n.string(localizationKey) }
}

public extension ChatMessage {
    /// 已删除消息仍带原文（正文或分片）。
    var hasRetainedContent: Bool {
        !content.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !parts.isEmpty
    }

    /// 按权益显示原文的副本（时间线、菜单、复制与翻译按普通消息处理）：`isDeleted` 置 false，删除原因保留在 `meta`，
    /// 界面据 `isRetainedReveal` 标“已撤回 / 对方已删除聊天记录”等并限制操作。
    func revealedForRetention() -> ChatMessage {
        var revealedMeta = meta
        revealedMeta.deletedReason = deletedReason ?? .recalled
        return ChatMessage(
            id: id, roomID: roomID, senderID: senderID, senderName: senderName, content: content,
            encryptedContent: encryptedContent, encryptionMetadata: encryptionMetadata,
            messageType: messageType, status: .sent, timestamp: timestamp, isDeleted: false, recalledByAdmin: false,
            isPinned: false, quotedMessage: quotedMessage, parts: parts, attachments: attachments, reactions: reactions,
            isEdited: isEdited, editedAt: editedAt, meta: revealedMeta, rawPayload: rawPayload, roomSeq: roomSeq, originalText: originalText
        )
    }

    /// 由 `revealedForRetention()` 得到的保留原文（只可复制、翻译、仅自己删除）。
    var isRetainedReveal: Bool { !isDeleted && deletedReason != nil }

    /// 保留原文的标签。
    var retainedLabel: RetainedMessageLabel? {
        guard isRetainedReveal else { return nil }
        switch deletedReason {
        case .deletedForBoth: return .peerDeletedChat
        case .historyCleared: return .peerClearedHistory
        default: return .recalled
        }
    }

    /// 已删除且仍带原文（正文、分片、附件或原始 JSON），但按当前规则不应显示：需要擦除。
    func needsRetentionPurge(_ policy: MessageRetentionPolicy) -> Bool {
        isDeleted && (hasRetainedContent || !attachments.isEmpty || rawPayload != nil) && !policy.showsOriginal(self)
    }

    /// 擦除保留的原文（权益失效、管理员撤回、未开通时收到撤回）：正文、分片、附件与服务端原始 JSON 一并清空。
    func strippedOfRetainedContent() -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: "",
            messageType: messageType,
            status: isDeleted ? .deleted : status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: false,
            quotedMessage: quotedMessage,
            parts: [],
            attachments: [],
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: nil,
            roomSeq: roomSeq,
            originalText: nil
        )
    }
}

/// 旧版本按账号缓存的权益（UserDefaults，JSON）。T044 起不再据此恢复“已开通”，激活账号时清除。
@MainActor
public final class EntitlementsCacheStore {
    public static let keyPrefix = "redcode.entitlements."
    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func load(accountID: String) -> AccountEntitlements? {
        guard !accountID.isEmpty, let data = defaults.data(forKey: Self.keyPrefix + accountID) else { return nil }
        return try? JSONDecoder().decode(AccountEntitlements.self, from: data)
    }

    public func save(_ entitlements: AccountEntitlements, accountID: String) {
        guard !accountID.isEmpty, let data = try? JSONEncoder().encode(entitlements) else { return }
        defaults.set(data, forKey: Self.keyPrefix + accountID)
    }

    public func remove(accountID: String) {
        guard !accountID.isEmpty else { return }
        defaults.removeObject(forKey: Self.keyPrefix + accountID)
    }
}

@MainActor
public final class EntitlementsController: ObservableObject {
    @Published public private(set) var entitlements: AccountEntitlements = .none

    /// 已删除消息原文可见规则（聊天页、会话列表、实时事件共用）。越过 `next_change_at` 仍未重新读到时按未开通。
    public var retentionPolicy: MessageRetentionPolicy {
        if let next = entitlements.nextChangeAt, next <= now() { return .hidden }
        return MessageRetentionPolicy(entitlements)
    }

    /// 保留类权益（撤回原文 / 对方清空保留）中任一项被撤销或到期：调用方立即擦除本地保留的原文。
    public var onRetentionRevoked: (@MainActor (MessageRetentionPolicy) -> Void)?
    /// 权益变化（含首次读取）。
    public var onChange: (@MainActor (AccountEntitlements) -> Void)?

    private let api: (any EntitlementsAPIService)?
    private let cache: EntitlementsCacheStore?
    private let now: @Sendable () -> Date
    private var accountID = ""
    private var token: (@MainActor () -> String?)?
    private var expiryTask: Task<Void, Never>?
    /// 本账号本次激活里已按哪条规则做过幂等擦除（服务端确认未开通时擦一次即可，避免每次刷新都扫全部缓存）。
    private var purgedPolicy: MessageRetentionPolicy?

    public init(
        api: (any EntitlementsAPIService)?,
        cache: EntitlementsCacheStore? = nil,
        now: @escaping @Sendable () -> Date = Date.init
    ) {
        self.api = api
        self.cache = cache
        self.now = now
    }

    deinit {
        expiryTask?.cancel()
    }

    /// 登录 / 切换账号：按未开通起步（不从本机缓存恢复“已开通”），再向服务端读取。
    public func activate(accountID: String, token: @escaping @MainActor () -> String?) async {
        if self.accountID != accountID {
            self.accountID = accountID
            purgedPolicy = nil
            // 旧版本写下的权益缓存不再作为依据，顺手清掉。
            cache?.remove(accountID: accountID)
            accept(.none, confirmed: false)
        }
        self.token = token
        await refresh()
    }

    /// 重新读取（WS 鉴权、回到前台、到达 `next_change_at`）。失败保留本进程内上次有效结果；
    /// 但已越过 `next_change_at` 时按未开通处理（并触发擦除）。
    public func refresh() async {
        guard let api, !accountID.isEmpty, let token = token?(), !token.isEmpty else {
            expireIfNeeded()
            return
        }
        let account = accountID
        do {
            let remote = try await api.fetchEntitlements(token: token)
            guard account == accountID else { return }
            accept(remote, confirmed: true)
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            // 旧服务端没有权益接口：按未开通处理。
            guard account == accountID else { return }
            accept(.none, confirmed: true)
        } catch {
            AppLog.warn("entitlements", "refresh failed", error: error)
            guard account == accountID else { return }
            expireIfNeeded()
        }
    }

    /// WebSocket `entitlements_update`：`data` 即完整权益，直接覆盖。
    public func apply(_ event: EntitlementsUpdateEvent) {
        guard !accountID.isEmpty else { return }
        accept(event.entitlements, confirmed: true)
    }

    /// 已越过 `next_change_at` 又没能重新读到：按未开通处理（收窄即擦除）。返回是否失效。
    @discardableResult
    public func expireIfNeeded() -> Bool {
        guard let next = entitlements.nextChangeAt, next <= now() else { return false }
        accept(.none, confirmed: false)
        return true
    }

    private final class WeakDetail {
        weak var value: ChatDetailController?
        init(_ value: ChatDetailController) { self.value = value }
    }

    private var boundDetails: [WeakDetail] = []

    /// 让聊天页控制器跟随权益：立即同步当前规则，之后每次变化（含到期、撤销）都推送，收窄时它会擦除保留原文。
    public func bind(_ detail: ChatDetailController) {
        boundDetails.removeAll { $0.value == nil || $0.value === detail }
        boundDetails.append(WeakDetail(detail))
        detail.setRetentionPolicy(retentionPolicy)
    }

    private func pushPolicyToBoundDetails() {
        boundDetails.removeAll { $0.value == nil }
        let policy = retentionPolicy
        for box in boundDetails { box.value?.setRetentionPolicy(policy) }
    }

    /// 退出登录：清空内存状态（缓存保留在本机，按账号区分）。
    public func reset() {
        expiryTask?.cancel()
        expiryTask = nil
        accountID = ""
        token = nil
        purgedPolicy = nil
        entitlements = .none
        pushPolicyToBoundDetails()
    }

    // MARK: 内部

    /// `confirmed`：结果来自服务端（接口或 WS 推送）。服务端确认某项保留类权益未开通时，即使之前也未开通，
    /// 也做一次幂等擦除（冷启动、上次擦除中途被杀、旧版本残留的原文都在这里清掉）；收窄（含到期）时总是擦除。
    private func accept(_ incoming: AccountEntitlements, confirmed: Bool) {
        // 之前的规则按原始权益算（到期刚失效时也要识别为收窄并擦除）。
        let previous = MessageRetentionPolicy(entitlements)
        let changed = incoming != entitlements
        entitlements = incoming
        scheduleExpiryRefresh(incoming.nextChangeAt)
        let current = retentionPolicy
        if previous != current { pushPolicyToBoundDetails() }
        let narrowed = (previous.viewRecalled && !current.viewRecalled) || (previous.peerHistoryView && !current.peerHistoryView)
        let idempotent = confirmed && (!current.viewRecalled || !current.peerHistoryView) && purgedPolicy != current
        if narrowed || idempotent {
            purgedPolicy = current
            boundDetails.removeAll { $0.value == nil }
            for box in boundDetails { try? box.value?.purgeRetainedContent() }
            onRetentionRevoked?(current)
        }
        if changed { onChange?(incoming) }
    }

    private func scheduleExpiryRefresh(_ at: Date?) {
        expiryTask?.cancel()
        expiryTask = nil
        guard let at else { return }
        let delay = max(at.timeIntervalSince(now()), 1)
        expiryTask = Task { [weak self] in
            try? await Task.sleep(nanoseconds: UInt64(min(delay, 7 * 86_400) * 1_000_000_000))
            guard !Task.isCancelled else { return }
            await self?.handleExpiry()
        }
    }

    private func handleExpiry() async {
        // 到期：服务端不推送，客户端到点重新读取；读取失败时按未开通处理，避免过期权益继续生效。
        let before = entitlements
        await refresh()
        if entitlements == before { expireIfNeeded() }
    }
}

/// 擦除本地缓存里保留的原文（权益失效时调用；未开通时同样适用）。
public enum RetainedContentPurger {
    /// 对每个房间缓存，把按当前规则不应显示原文的已删除消息擦除，返回擦除的条数。
    @MainActor
    @discardableResult
    public static func purge(messageCacheStore: any MessageCacheStore, policy: MessageRetentionPolicy) -> Int {
        purgeReturningIDs(messageCacheStore: messageCacheStore, policy: policy).values.reduce(0) { $0 + $1.count }
    }

    /// 同 `purge`，返回每个房间被擦除的消息 ID（会话列表据此擦掉末条预览）。
    @MainActor
    public static func purgeReturningIDs(messageCacheStore: any MessageCacheStore, policy: MessageRetentionPolicy) -> [String: Set<String>] {
        var purged: [String: Set<String>] = [:]
        let roomIDs = (try? messageCacheStore.listRoomIDs()) ?? []
        for roomID in roomIDs {
            guard let drafts = try? messageCacheStore.loadMessages(roomID: roomID) else { continue }
            let messages = drafts.map(ChatMessage.init(cacheDraft:))
            var ids = Set<String>()
            let updated = messages.map { message -> ChatMessage in
                guard message.needsRetentionPurge(policy) else { return message }
                ids.insert(message.id)
                return message.strippedOfRetainedContent()
            }
            if !ids.isEmpty {
                purged[roomID] = ids
                try? messageCacheStore.saveMessages(roomID: roomID, messages: updated.map(\.cacheDraft))
            }
        }
        return purged
    }
}
