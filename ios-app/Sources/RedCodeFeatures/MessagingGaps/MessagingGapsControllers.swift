import Foundation
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

// 019 共享逻辑：资料页媒体分段、个人二维码令牌、拉群隐私与例外名单、自动翻译设置、拉人结果提示、
// 已注销对方展示、删除确认框。iOS 与 macOS 共用，视图只负责画。

// MARK: - 资料页媒体 / 文件 / 链接 / 语音分段（FR-021）

@MainActor
public final class RoomMediaController: ObservableObject {
    public enum Source: Equatable, Sendable {
        /// 服务端分页。
        case server
        /// E2EE / relay_only：只显示本设备已有的内容。
        case localOnly
    }

    @Published public private(set) var kind: RoomMediaKind = .media
    @Published public private(set) var items: [RoomMediaItem] = []
    @Published public private(set) var hasMore = false
    @Published public private(set) var isLoading = false
    @Published public private(set) var source: Source = .server
    @Published public private(set) var errorMessage: String?

    public let roomID: String
    private let api: (any MessagingGapsAPIService)?
    private let messageCacheStore: (any MessageCacheStore)?
    private let token: @MainActor () -> String?
    private var cursor: String?
    private var generation = 0
    public static let pageSize = 50

    public init(
        roomID: String,
        api: (any MessagingGapsAPIService)?,
        messageCacheStore: (any MessageCacheStore)?,
        token: @escaping @MainActor () -> String?
    ) {
        self.roomID = roomID
        self.api = api
        self.messageCacheStore = messageCacheStore
        self.token = token
    }

    /// 切换分段并重新加载第一页。
    public func select(_ kind: RoomMediaKind) async {
        self.kind = kind
        await reload()
    }

    public func reload() async {
        generation += 1
        cursor = nil
        items = []
        hasMore = false
        errorMessage = nil
        await loadPage(generation: generation)
    }

    public func loadMore() async {
        guard hasMore, !isLoading, source == .server else { return }
        await loadPage(generation: generation)
    }

    private func loadPage(generation mine: Int) async {
        guard let api, let token = token(), !token.isEmpty else {
            useLocal()
            return
        }
        isLoading = true
        defer { if mine == generation { isLoading = false } }
        do {
            let page = try await api.fetchRoomMedia(roomID: roomID, kind: kind, before: cursor, limit: Self.pageSize, token: token)
            guard mine == generation else { return }
            guard page.available else {
                useLocal()
                return
            }
            source = .server
            items += page.items
            hasMore = page.hasMore && page.nextCursor != nil
            cursor = page.nextCursor
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            guard mine == generation else { return }
            useLocal()
        } catch {
            guard mine == generation else { return }
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    private func useLocal() {
        source = .localOnly
        hasMore = false
        let messages = (try? messageCacheStore?.loadMessages(roomID: roomID).map(ChatMessage.init(cacheDraft:))) ?? []
        items = Self.localItems(messages, kind: kind)
    }

    /// 从本地缓存的消息推出分段内容（时间倒序；已删除消息与贴纸不计）。
    public nonisolated static func localItems(_ messages: [ChatMessage], kind: RoomMediaKind) -> [RoomMediaItem] {
        var result: [RoomMediaItem] = []
        for message in messages.sorted(by: { $0.timestamp > $1.timestamp }) where !message.isDeleted {
            switch kind {
            case .link:
                for (index, url) in RoomMediaLinks.extract(from: message.content).enumerated().reversed() {
                    result.append(RoomMediaItem(
                        messageID: message.id, senderID: message.senderID, createdAt: message.timestamp,
                        itemType: .link, position: index, url: url, linkPreview: message.linkPreview
                    ))
                }
            default:
                for part in message.parts.sorted(by: { $0.position > $1.position }) {
                    guard let attachment = part.attachment, part.isSupported else { continue }
                    let type: RoomMediaItem.ItemType
                    switch part.partType {
                    case .image where part.extra?.sticker == nil: type = .image
                    case .video: type = .video
                    case .file: type = .file
                    case .audio: type = .audio
                    default: continue
                    }
                    let matches: Bool
                    switch kind {
                    case .media: matches = type == .image || type == .video
                    case .file: matches = type == .file
                    case .voice: matches = type == .audio
                    case .link: matches = false
                    }
                    guard matches else { continue }
                    result.append(RoomMediaItem(
                        messageID: message.id, senderID: message.senderID, createdAt: message.timestamp,
                        itemType: type, position: part.position,
                        attachmentKey: attachment.key, attachmentName: attachment.name, attachmentMime: attachment.mimeType,
                        attachmentSize: attachment.size, width: attachment.width, height: attachment.height,
                        durationMilliseconds: attachment.durationMilliseconds, thumbnailKey: attachment.thumbnailKey
                    ))
                }
            }
        }
        return result
    }
}

/// 正文链接提取（与服务端 `message_links` 规则一致：`http(s)://`、`www.` 补 `https://`，去末尾标点，去重，最多 20 个）。
public enum RoomMediaLinks {
    public static let maxPerMessage = 20
    private static let pattern = try! NSRegularExpression(pattern: #"(?i)\b(?:https?://|www\.)[^\s<>"']+"#)

    public static func extract(from text: String) -> [String] {
        let ns = text as NSString
        var seen = Set<String>()
        var result: [String] = []
        for match in pattern.matches(in: text, range: NSRange(location: 0, length: ns.length)) {
            var url = ns.substring(with: match.range)
            while let last = url.last, ".,;:!?)]}>。，；：！？）」』".contains(last) { url.removeLast() }
            if url.lowercased().hasPrefix("www.") { url = "https://" + url }
            guard url.count > 8, seen.insert(url).inserted else { continue }
            result.append(url)
            if result.count >= maxPerMessage { break }
        }
        return result
    }
}

// MARK: - 我的二维码（FR-023）

@MainActor
public final class UserQRCodeController: ObservableObject {
    @Published public private(set) var token: UserQRToken?
    @Published public private(set) var isLoading = false
    @Published public private(set) var isResetting = false
    @Published public private(set) var errorMessage: String?
    /// 服务端不支持令牌（旧服务端）：回退为固定内容旧码 `redcode-im://user/{uuid}`。
    @Published public private(set) var usesLegacyPayload = false

    private let api: (any MessagingGapsAPIService)?
    private let userID: String
    private let accessToken: @MainActor () -> String?

    public init(api: (any MessagingGapsAPIService)?, userID: String, accessToken: @escaping @MainActor () -> String?) {
        self.api = api
        self.userID = userID
        self.accessToken = accessToken
        usesLegacyPayload = api == nil
    }

    /// 二维码内容：令牌码优先；旧服务端回退旧码。
    public var payload: String? {
        if let token { return token.qrContent }
        return usesLegacyPayload ? QrContentParser.userPayload(userID: userID) : nil
    }

    public func load() async {
        guard let api, let access = accessToken(), !access.isEmpty else {
            usesLegacyPayload = true
            return
        }
        isLoading = true
        defer { isLoading = false }
        do {
            token = try await api.fetchQRToken(token: access)
            usesLegacyPayload = false
            errorMessage = nil
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            usesLegacyPayload = true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 重置（调用方先二次确认）：旧码立即失效。
    @discardableResult
    public func reset() async -> Bool {
        guard let api, let access = accessToken(), !access.isEmpty, !isResetting else { return false }
        isResetting = true
        defer { isResetting = false }
        do {
            token = try await api.resetQRToken(token: access)
            errorMessage = nil
            return true
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// WebSocket `user_qr_token_update`（其它设备重置）。
    public func apply(_ update: UserQRToken) {
        token = update
        usesLegacyPayload = false
    }
}

// MARK: - 拉群隐私与例外名单（FR-034）

@MainActor
public final class PrivacyExceptionsController: ObservableObject {
    @Published public private(set) var lists: [PrivacyExceptionRule: PrivacyExceptionList] = [:]
    @Published public private(set) var isLoading = false
    @Published public private(set) var isSaving = false
    @Published public private(set) var errorMessage: String?
    @Published public private(set) var isSupported = true

    private let api: (any MessagingGapsAPIService)?
    private let token: @MainActor () -> String?

    public init(api: (any MessagingGapsAPIService)?, token: @escaping @MainActor () -> String?) {
        self.api = api
        self.token = token
        isSupported = api != nil
    }

    public func list(_ rule: PrivacyExceptionRule) -> PrivacyExceptionList {
        lists[rule] ?? PrivacyExceptionList(rule: rule)
    }

    /// 进入隐私页时读取（服务端不推事件）。
    public func load() async {
        guard let api, let token = token(), !token.isEmpty else { return }
        isLoading = true
        defer { isLoading = false }
        do {
            for list in try await api.fetchPrivacyExceptions(rule: nil, token: token) { lists[list.rule] = list }
            isSupported = true
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            isSupported = false
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
        }
    }

    /// 设置某人的例外：true 总是允许、false 从不允许、nil 移除。乐观更新，失败回滚。
    @discardableResult
    public func set(_ userID: String, rule: PrivacyExceptionRule, allow: Bool?) async -> Bool {
        let previous = list(rule)
        let next = previous.setting(userID, allow: allow)
        return await save(next, previous: previous)
    }

    /// 整体替换一个名单（选人页确认后）。
    @discardableResult
    public func replace(rule: PrivacyExceptionRule, alwaysAllow: [String], neverAllow: [String]) async -> Bool {
        let previous = list(rule)
        let never = Array(neverAllow.prefix(PrivacyExceptionList.maxUsersPerList))
        let always = Array(alwaysAllow.filter { !never.contains($0) }.prefix(PrivacyExceptionList.maxUsersPerList))
        return await save(PrivacyExceptionList(rule: rule, alwaysAllow: always, neverAllow: never), previous: previous)
    }

    private func save(_ next: PrivacyExceptionList, previous: PrivacyExceptionList) async -> Bool {
        guard let api, let token = token(), !token.isEmpty else { return false }
        guard next.alwaysAllow.count <= PrivacyExceptionList.maxUsersPerList,
              next.neverAllow.count <= PrivacyExceptionList.maxUsersPerList else {
            errorMessage = RedCodeL10n.format("v4_privacy_exception_limit", PrivacyExceptionList.maxUsersPerList)
            return false
        }
        lists[next.rule] = next
        isSaving = true
        defer { isSaving = false }
        do {
            lists[next.rule] = try await api.replacePrivacyExceptions(next, token: token)
            errorMessage = nil
            return true
        } catch {
            lists[next.rule] = previous
            errorMessage = RedCodeUserText.message(for: error)
            return false
        }
    }

    public func clearError() { errorMessage = nil }
}

/// 拉人进群的结果提示（FR-034）：“已向 X 发送邀请” / “X 拒绝被拉入”。
public enum GroupInviteOutcome {
    /// 结果文案；没有改发邀请、也没有被拒绝时返回 nil（直接加入的沿用原提示）。
    public static func message(invited: [String], rejected: [String], name: (String) -> String) -> String? {
        var parts: [String] = []
        if !invited.isEmpty { parts.append(RedCodeL10n.format("v4_group_invite_sent", joinedNames(invited, name: name))) }
        if !rejected.isEmpty { parts.append(RedCodeL10n.format("v4_group_invite_rejected", joinedNames(rejected, name: name))) }
        return parts.isEmpty ? nil : parts.joined(separator: "\n")
    }

    public static func message(for result: AddMembersResult, name: (String) -> String) -> String? {
        message(invited: result.invitedUserIDs, rejected: result.rejectedUserIDs, name: name)
    }

    public static func message(for result: CreateGroupResult, name: (String) -> String) -> String? {
        message(invited: result.invitedUserIDs, rejected: result.rejectedUserIDs, name: name)
    }

    /// 添加成员（`POST /rooms/{id}/members/add`）的完整结果：“X 已加入群聊 / 其中 X 曾被移出 / 已向 X 发送群邀请 / X 因隐私设置无法添加”，
    /// 每类一行；都为空（全部已是成员被跳过）时返回 nil。
    public static func addMembersMessage(for result: AddMembersResult, name: (String) -> String) -> String? {
        var parts: [String] = []
        if !result.addedUserIDs.isEmpty {
            parts.append(RedCodeL10n.format("v4_group_add_joined", joinedNames(result.addedUserIDs, name: name)))
        }
        if !result.readdedUserIDs.isEmpty {
            parts.append(RedCodeL10n.format("v4_group_add_readded", joinedNames(result.readdedUserIDs, name: name)))
        }
        if !result.invitedUserIDs.isEmpty {
            parts.append(RedCodeL10n.format("v4_group_invite_sent", joinedNames(result.invitedUserIDs, name: name)))
        }
        if !result.rejectedUserIDs.isEmpty {
            parts.append(RedCodeL10n.format("v4_group_add_rejected", joinedNames(result.rejectedUserIDs, name: name)))
        }
        return parts.isEmpty ? nil : parts.joined(separator: "\n")
    }

    /// 最多列 3 个名字，其余以“等 N 人”结尾。
    static func joinedNames(_ ids: [String], name: (String) -> String) -> String {
        let names = ids.prefix(3).map(name)
        let joined = names.joined(separator: RedCodeL10n.string("v4_list_separator"))
        return ids.count > 3 ? RedCodeL10n.format("v4_names_and_more", joined, ids.count) : joined
    }
}

// MARK: - 自动翻译设置（FR-030，中文特供能力，按权益显示）

/// 翻译语言白名单（与服务端 `/translate` 一致）。
public enum AutoTranslationLanguage: String, CaseIterable, Equatable, Sendable {
    case zh
    case en
    case es

    public var titleKey: String { "v4_translate_lang_\(rawValue)" }
}

@MainActor
public final class AutoTranslationSettingsController: ObservableObject {
    @Published public private(set) var errorMessage: String?

    private let userSettings: V4UserSettingsController
    private let api: (any MessagingGapsAPIService)?
    private let token: @MainActor () -> String?
    private var cancellable: AnyCancellable?

    public init(userSettings: V4UserSettingsController, api: (any MessagingGapsAPIService)?, token: @escaping @MainActor () -> String?) {
        self.userSettings = userSettings
        self.api = api
        self.token = token
        cancellable = userSettings.objectWillChange.sink { [weak self] _ in self?.objectWillChange.send() }
    }

    public var settings: UserSettings { userSettings.settings ?? .defaults }
    public var isAvailable: Bool { userSettings.showsServerSettings }

    public func load() async { await userSettings.load() }

    public func setReceiveAuto(_ on: Bool) async {
        var patch = UserSettingsPatch()
        patch.translateReceiveAuto = on
        await userSettings.update(patch)
    }

    public func setKeepOriginal(_ on: Bool) async {
        var patch = UserSettingsPatch()
        patch.translateKeepOriginal = on
        await userSettings.update(patch)
    }

    /// nil 跟随界面语言。
    public func setTargetLanguage(_ language: AutoTranslationLanguage?) async {
        var patch = UserSettingsPatch()
        patch.translateTargetLang = .some(language?.rawValue)
        await userSettings.update(patch)
    }

    public func toggleSkipLanguage(_ language: AutoTranslationLanguage) async {
        var skip = settings.translateSkipLangs
        if let index = skip.firstIndex(of: language.rawValue) { skip.remove(at: index) } else { skip.append(language.rawValue) }
        var patch = UserSettingsPatch()
        patch.translateSkipLangs = skip
        await userSettings.update(patch)
    }

    /// 按会话设置（`PUT /rooms/{id}/translation-preference`）；成功返回服务端结果。
    public func setRoomPreference(roomID: String, mode: RoomTranslationMode, peerLang: AutoTranslationLanguage?) async -> RoomTranslationPreference? {
        guard let api, let token = token(), !token.isEmpty else { return nil }
        do {
            let saved = try await api.updateTranslationPreference(
                RoomTranslationPreference(roomID: roomID, mode: mode, peerLang: peerLang?.rawValue),
                token: token
            )
            errorMessage = nil
            return saved
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            return nil
        }
    }

    /// 某会话是否自动翻译接收的消息：会话设置优先，否则跟随账号设置。
    public nonisolated static func receivesAutoTranslation(roomMode: Int, account: UserSettings) -> Bool {
        switch RoomTranslationMode(rawValue: roomMode) ?? .followAccount {
        case .on: true
        case .off: false
        case .followAccount: account.translateReceiveAuto
        }
    }

    /// 某语言是否跳过自动翻译（“不翻译的语言”）。
    public nonisolated static func skips(language: String?, account: UserSettings) -> Bool {
        guard let language = language?.lowercased().split(separator: "-").first.map(String.init) else { return false }
        return account.translateSkipLangs.contains { $0.lowercased() == language }
    }
}

// MARK: - 已注销的对方（FR-015）

public enum PeerAccountPresentation {
    /// 好友列表 / 会话名：备注优先，加“（已注销）”。
    public static func displayName(remark: String?, nickname: String?, username: String, accountDeleted: Bool) -> String {
        let base = [remark, nickname]
            .compactMap { $0?.trimmingCharacters(in: .whitespacesAndNewlines) }
            .first { !$0.isEmpty } ?? username
        return accountDeleted ? RedCodeL10n.format("v4_account_deleted_name", base) : base
    }

    /// 会话列表 / 聊天顶栏的会话名：收藏夹本地化；私聊好友备注优先；对方已注销加“（已注销）”。
    public static func conversationTitle(for chat: ChatSummary, remarks: [String: String]) -> String {
        let base = V4ChatRowModel.title(for: chat, remarks: remarks)
        return chat.peerDeleted && chat.roomType == .privateChat ? RedCodeL10n.format("v4_account_deleted_name", base) : base
    }

    public static func displayName(for friend: FriendInfo) -> String {
        displayName(remark: friend.remark, nickname: friend.user.nickname, username: friend.user.username, accountDeleted: friend.user.isAccountDeleted)
    }

    /// 群消息发送者名：删号者加“已注销”。
    public static func senderName(_ name: String, accountDeleted: Bool) -> String {
        accountDeleted ? RedCodeL10n.format("v4_account_deleted_name", name) : name
    }

    /// 会话顶部常驻提示（私聊对方已注销）。
    public static var bannerText: String { RedCodeL10n.string("v4_peer_account_deleted_banner") }

    /// 输入框禁用时的占位文案。
    public static var composerPlaceholder: String { RedCodeL10n.string("v4_peer_account_deleted_composer") }
}

// MARK: - 删除确认框（FR-005）

/// 消息删除确认框：私聊可勾“同时为对方删除”（全部是自己发出的已送达消息时，调用撤回）。
public struct MessageDeleteConfirmation: Equatable, Sendable {
    public let count: Int
    /// 私聊且全部为自己的可撤回消息：显示“同时为 X 删除”勾选项。
    public let offersDeleteForPeer: Bool
    public let peerName: String?
    /// 单条相册消息（多于 1 张图片 / 视频）的张数：删除会删整组，确认文案需注明（审查发现 7）；其它为 nil。
    public let albumMediaCount: Int?

    public init(messages: [ChatMessage], currentUserID: String, roomType: ChatType, peerName: String?, peerAccountDeleted: Bool = false) {
        count = messages.count
        if messages.count == 1, let only = messages.first {
            let media = only.parts.filter { $0.attachment != nil && ($0.partType == .image || $0.partType == .video) }.count
            albumMediaCount = media > 1 ? media : nil
        } else {
            albumMediaCount = nil
        }
        let ownDelivered = !messages.isEmpty && messages.allSatisfy {
            $0.senderID == currentUserID && !$0.isDeleted && !$0.id.hasPrefix("local-") && $0.status != .failed && $0.status != .sending
        }
        offersDeleteForPeer = roomType == .privateChat && ownDelivered && !peerAccountDeleted
        self.peerName = peerName
    }

    public var title: String {
        count > 1 ? RedCodeL10n.format("v4_delete_messages_title", count) : RedCodeL10n.string("v4_delete_message_title")
    }

    /// 确认面板正文：“只从你的设备上删除…”，相册消息追加“将删除整组 N 张”。
    public var message: String {
        let base = RedCodeL10n.string("v4_delete_message_text")
        guard let albumMediaCount else { return base }
        return base + "\n" + RedCodeL10n.format("v4_delete_album_note", albumMediaCount)
    }

    public var checkboxTitle: String? {
        guard offersDeleteForPeer else { return nil }
        return RedCodeL10n.format("v4_delete_also_for_peer", peerName ?? RedCodeL10n.string("v4_peer_generic"))
    }
}

/// 会话删除确认框：私聊“删除聊天”（可勾同时为对方删除），群聊“退出并删除”。
public struct ChatDeleteConfirmation: Equatable, Sendable {
    public let isGroup: Bool
    public let offersDeleteForPeer: Bool
    public let name: String

    public init(chat: ChatSummary) {
        isGroup = chat.roomType == .group
        offersDeleteForPeer = chat.roomType == .privateChat && !chat.peerDeleted
        name = chat.displayName
    }

    public var title: String {
        isGroup ? RedCodeL10n.string("v4_chat_leave_and_delete_title") : RedCodeL10n.string("v4_chat_delete_title")
    }

    public var message: String {
        isGroup ? RedCodeL10n.format("v4_chat_leave_and_delete_message", name) : RedCodeL10n.format("v4_chat_delete_message", name)
    }

    public var checkboxTitle: String? {
        offersDeleteForPeer ? RedCodeL10n.format("v4_delete_also_for_peer", name) : nil
    }

    public var confirmTitle: String {
        isGroup ? RedCodeL10n.string("v4_chat_leave_and_delete_action") : RedCodeL10n.string("chat_delete")
    }

    public func options(deleteForPeer: Bool) -> ChatDeleteOptions {
        isGroup ? ChatDeleteOptions(leaveGroup: true) : ChatDeleteOptions(forBoth: deleteForPeer && offersDeleteForPeer)
    }
}

// MARK: - 举报附带最近聊天记录（FR-033）

public enum ReportContextBuilder {
    /// E2EE / relay_only 时客户端提交的最近消息（最多 20 条、按时间正序；已删除与系统消息不计，只记附件类型与文件名）。
    public static func clientMessages(_ messages: [ChatMessage]) -> [ReportContextMessage] {
        let recent = messages
            .filter { !$0.isDeleted && $0.messageType != .system && !$0.id.hasPrefix("local-") }
            .sorted { $0.timestamp < $1.timestamp }
            .suffix(ReportContextOptions.maxContextMessages)
        return recent.map { message in
            ReportContextMessage(
                messageID: message.id,
                senderID: message.senderID,
                senderName: message.senderName,
                messageType: message.messageType.rawValue,
                text: message.content,
                createdAt: message.timestamp,
                attachments: message.parts.compactMap { part in
                    part.attachment.map { ReportContextMessage.Attachment(type: part.partType.rawValue, name: $0.name) }
                }
            )
        }
    }
}

// MARK: - 个人简介（FR-022）

/// 个人简介读写：进入页面读取本人简介，单独保存（≤70 个 Unicode 字符，与服务端一致）。
@MainActor
public final class UserBioController: ObservableObject {
    @Published public var text = ""
    @Published public private(set) var saved = ""
    @Published public private(set) var isSaving = false
    @Published public private(set) var notice: String?
    @Published public private(set) var isError = false

    public static var maxLength: Int { MessagingGapsAPIClient.signatureMaxLength }

    private let api: any MessagingGapsAPIService
    private let userID: String
    private let token: @MainActor () -> String?

    public init(api: any MessagingGapsAPIService, userID: String, token: @escaping @MainActor () -> String?) {
        self.api = api
        self.userID = userID
        self.token = token
    }

    public var length: Int { MessagingGapsAPIClient.signatureLength(text) }
    public var trimmed: String { text.trimmingCharacters(in: .whitespacesAndNewlines) }
    public var isTooLong: Bool { length > Self.maxLength }
    public var canSave: Bool { !isSaving && trimmed != saved && !isTooLong }

    public func load() async {
        guard let token = token(), !token.isEmpty,
              let value = try? await api.fetchSignature(userID: userID, token: token) else { return }
        saved = value
        text = value
    }

    @discardableResult
    public func save() async -> Bool {
        guard let token = token(), !token.isEmpty else { return false }
        guard !isTooLong else {
            notice = RedCodeL10n.format("v4_bio_too_long", Self.maxLength)
            isError = true
            return false
        }
        guard canSave else { return false }
        isSaving = true
        defer { isSaving = false }
        do {
            try await api.updateSignature(trimmed, token: token)
            saved = trimmed
            text = trimmed
            notice = RedCodeL10n.string("v4_bio_saved")
            isError = false
            return true
        } catch {
            notice = RedCodeUserText.message(for: error)
            isError = true
            return false
        }
    }
}

// MARK: - 发送翻译（014 msg.send_translation + 019 translate_keep_original）

/// 发送前翻译的发送载荷：`content` 是对方看到的正文（译文），`originalText` 是发送人自己的原文（走请求体 `original_text`，
/// 服务端只回给发送人本人）。不再把原文拼进正文（旧拼接会让对方也看到我们的原文）。
public struct SendTranslationPayload: Equatable, Sendable {
    public let content: String
    public let originalText: String?

    public init(content: String, originalText: String? = nil) {
        self.content = content
        self.originalText = originalText
    }
}

/// 发送前翻译的载荷组合：`keepOriginal`（账号设置“发出翻译时保留原文”）为 true 且确有译文时，`originalText` = 用户输入的原文；
/// 否则只发译文。译文为空或与原文相同时只发原文（不带 `originalText`）。聊天页的发送前翻译入口见 `SendTranslationController`，规则供各端共用。
public enum SendTranslationComposer {
    public static func compose(original: String, translated: String?, keepOriginal: Bool) -> SendTranslationPayload {
        let source = original.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let translated = translated?.trimmingCharacters(in: .whitespacesAndNewlines),
              !translated.isEmpty, translated != source else { return SendTranslationPayload(content: source) }
        return SendTranslationPayload(content: translated, originalText: keepOriginal ? source : nil)
    }
}
