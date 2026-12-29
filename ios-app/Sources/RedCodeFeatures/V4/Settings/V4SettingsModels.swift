import Foundation
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

// v4 设置与我的（011 T030）的纯逻辑与控制器：设置首页入口可见性（版本形态、服务端能力）、用户级服务端设置的
// 读取 / 乐观更新 / 失败回滚 / WebSocket 合并、会话分组的编辑校验与增删改排序、外观选项。视图只负责显示。

// MARK: - 服务端能力

/// 服务端是否有 v4 用户设置接口：未知（还没探测或探测失败）、有、没有（v3 服务端 404/405）。
public enum V4ServerSettingsSupport: Equatable, Sendable {
    case unknown
    case supported
    case unsupported
}

// MARK: - 设置首页入口

/// 设置 Tab 首页的入口（原型 `settingsRoot`），按分组排列；不显示的入口由 `visibleSections` 过滤。
public enum V4SettingsEntry: String, CaseIterable, Identifiable, Sendable {
    case favorites
    case devices
    /// 023：我的订阅（当前套餐与兑换码）。
    case subscription
    case notifications
    case privacy
    case data
    case appearance
    case folders
    case language
    /// 019 FR-030：自动翻译（中文特供能力，按权益显示）。
    case autoTranslate = "auto-translate"
    case stickers
    case accountSecurity = "account-security"
    case feedback
    case networkDiagnostics = "network-diagnostics"
    case about

    public var id: String { rawValue }

    public var titleKey: String {
        switch self {
        case .favorites: "my_favorites"
        case .devices: "login_devices"
        case .subscription: "my_subscription_title"
        case .notifications: "v4_settings_notifications"
        case .privacy: "v4_settings_privacy"
        case .data: "v4_settings_data"
        case .appearance: "v4_settings_appearance"
        case .folders: "v4_settings_folders"
        case .language: "language"
        case .autoTranslate: "v4_auto_translate_title"
        case .stickers: "my_stickers"
        case .accountSecurity: "account_security"
        case .feedback: "feedback"
        case .networkDiagnostics: "network_diagnostics"
        case .about: "v4_settings_about"
        }
    }

    public var title: String { RedCodeL10n.string(titleKey) }

    public var iconName: String {
        switch self {
        case .favorites: "star"
        case .devices: "devices"
        case .subscription: "crown"
        case .notifications: "bell"
        case .privacy: "lock"
        case .data: "data"
        case .appearance: "palette"
        case .folders: "folder"
        case .language: "globe"
        case .autoTranslate: "translate"
        case .stickers: "sticker"
        case .accountSecurity: "shield"
        case .feedback: "help"
        case .networkDiagnostics: "wifi"
        case .about: "info"
        }
    }

    public var tint: V4IconTint {
        switch self {
        case .favorites: .purple
        case .devices: .orange
        case .subscription: .indigo
        case .notifications: .red
        case .privacy: .gray
        case .data: .green
        case .appearance: .teal
        case .folders: .indigo
        case .language: .purple
        case .autoTranslate: .blue
        case .stickers: .orange
        case .accountSecurity: .yellow
        case .feedback: .orange
        case .networkDiagnostics: .teal
        case .about: .teal
        }
    }

    public var accessibilityID: String { "settings-\(rawValue)" }

    /// 原型分组：收藏 / 设备 / 我的订阅（023，原型无此项，按账号类入口放在首组末尾）；通知 … 语言；账号与安全；帮助 / 关于。
    public static let sections: [[V4SettingsEntry]] = [
        [.favorites, .devices, .subscription],
        [.notifications, .privacy, .data, .appearance, .folders, .language, .autoTranslate, .stickers],
        [.accountSecurity],
        [.feedback, .networkDiagnostics, .about],
    ]

    /// 当前可见的入口：
    /// - 语言：只有正常版显示（西语固定版 `es` 隐藏，界面恒为西语）；
    /// - 聊天分组：分组保存在服务端，只有 v4 服务端（会话分组接口可用）显示；
    /// - 收藏夹、网络诊断：依赖由其它模块注入，缺失时隐藏；
    /// - 自动翻译：账号权益开通（`AccountEntitlements.showsAutoTranslationSettings`）时才显示（019 FR-030）；
    /// - 我的订阅：有兑换接口依赖时显示（023，生产装配总会提供）。
    /// 空分组整组去掉。
    public static func visibleSections(
        edition: AppEdition,
        foldersSupport: V4ChatServerSupport,
        hasFavorites: Bool,
        hasNetworkDiagnostics: Bool,
        hasAutoTranslation: Bool = false,
        hasSubscription: Bool = true
    ) -> [[V4SettingsEntry]] {
        sections.map { section in
            section.filter { entry in
                switch entry {
                case .language: AppFeatureFlags.languageSwitcherVisible(for: edition)
                case .folders: foldersSupport == .supported
                case .favorites: hasFavorites
                case .networkDiagnostics: hasNetworkDiagnostics
                case .autoTranslate: hasAutoTranslation
                case .subscription: hasSubscription
                default: true
                }
            }
        }
        .filter { !$0.isEmpty }
    }
}

// MARK: - 隐私选项

public extension UserSettings.Visibility {
    var titleKey: String {
        switch self {
        case .everyone: "v4_privacy_everyone"
        case .contacts: "v4_privacy_contacts"
        case .nobody: "v4_privacy_nobody"
        }
    }

    var title: String { RedCodeL10n.string(titleKey) }
}

public extension UserSettings.FriendRequestPolicy {
    var titleKey: String {
        switch self {
        case .everyone: "v4_privacy_everyone"
        case .friendsOfFriends: "v4_privacy_friends_of_friends"
        case .nobody: "v4_privacy_nobody"
        }
    }

    var title: String { RedCodeL10n.string(titleKey) }
}

public extension UserSettings.GroupInvitePolicy {
    var titleKey: String {
        switch self {
        case .everyone: "v4_privacy_group_invite_everyone"
        case .contacts: "v4_privacy_group_invite_contacts"
        case .nobody: "v4_privacy_group_invite_nobody"
        }
    }

    var title: String { RedCodeL10n.string(titleKey) }
}

// MARK: - 用户级服务端设置控制器

/// 隐私 / 通知 / 发送链接预览等服务端设置（FR-024～026）：
/// - `load`：首次读取；v3 服务端 404/405 记为不支持（界面隐藏这些项，本机项照常），网络错误保留已知值；
/// - `update`：乐观更新——先改本地并刷新界面，请求失败时把本次改动的字段改回原值（若期间被其它端的更新覆盖则不动），并给出提示；
/// - `apply(event:)`：WebSocket `user_settings_update` 与接口返回都按 `updated_at` 合并，新者胜；
/// - `resetNotifications`：恢复通知默认值与各会话通知设置。
@MainActor
public final class V4UserSettingsController: ObservableObject {
    @Published public private(set) var settings: UserSettings?
    @Published public private(set) var support: V4ServerSettingsSupport
    @Published public private(set) var isLoading = false
    @Published public private(set) var isResetting = false
    /// 一次性提示（保存失败、重置结果），界面显示后调用 `clearMessage`。
    @Published public private(set) var message: String?

    private let api: (any UserSettingsAPIService)?
    private let token: @MainActor () -> String?
    /// 收到 `room_notifications_reset`（或本机重置成功）时通知会话列表刷新静音状态。
    public var onRoomNotificationsReset: (@MainActor () -> Void)?
    /// 发送链接预览开关变化（输入框据此决定是否解析预览）。
    public var onLinkPreviewEnabledChange: (@MainActor (Bool) -> Void)?

    public init(api: (any UserSettingsAPIService)?, token: @escaping @MainActor () -> String?) {
        self.api = api
        self.token = token
        support = api == nil ? .unsupported : .unknown
    }

    /// 服务端设置项是否显示：读取成功且服务端支持。
    public var showsServerSettings: Bool { support == .supported && settings != nil }

    public func clearMessage() { message = nil }

    public func load() async {
        guard let api, let token = token() else { return }
        isLoading = true
        defer { isLoading = false }
        do {
            let remote = try await api.fetchUserSettings(token: token)
            support = .supported
            accept(remote)
        } catch let failure as NetworkFailure where failure.isMissingEndpoint && failure.serverCode == nil {
            support = .unsupported
            settings = nil
        } catch {
            // 断网、超时、服务端错误：保留上次结果，下次进入页面再试。
        }
    }

    /// 部分更新（乐观）。返回是否保存成功。
    @discardableResult
    public func update(_ patch: UserSettingsPatch) async -> Bool {
        guard !patch.isEmpty, let api, let token = token(), let previous = settings else { return false }
        let optimistic = previous.applying(patch)
        settings = optimistic
        notifyLinkPreview(old: previous, new: optimistic)
        do {
            let saved = try await api.updateUserSettings(patch, token: token)
            accept(saved)
            return true
        } catch {
            if let current = settings {
                let reverted = Self.rollback(current: current, optimistic: optimistic, previous: previous, patch: patch)
                settings = reverted
                notifyLinkPreview(old: current, new: reverted)
            }
            message = RedCodeL10n.string("v4_settings_save_failed")
            return false
        }
    }

    /// 重置通知设置：成功后会话通知设置也已恢复，通知会话列表刷新。
    @discardableResult
    public func resetNotifications() async -> Bool {
        guard let api, let token = token(), !isResetting else { return false }
        isResetting = true
        defer { isResetting = false }
        do {
            let result = try await api.resetNotificationSettings(token: token)
            accept(result.settings, force: true)
            onRoomNotificationsReset?()
            message = RedCodeL10n.string("v4_notifications_reset_done")
            return true
        } catch {
            message = RedCodeUserText.message(for: error)
            return false
        }
    }

    /// WebSocket `user_settings_update`（其它设备的修改，或本机请求的回推）。
    public func apply(event: UserSettingsUpdateEvent) {
        support = .supported
        accept(event.settings)
        if event.roomNotificationsReset { onRoomNotificationsReset?() }
    }

    /// 退出登录：清空本账号的设置。
    public func reset() {
        settings = nil
        support = api == nil ? .unsupported : .unknown
        message = nil
    }

    private func accept(_ incoming: UserSettings, force: Bool = false) {
        let old = settings
        let next = force ? incoming : Self.merged(current: settings, incoming: incoming)
        settings = next
        if let old { notifyLinkPreview(old: old, new: next) } else { onLinkPreviewEnabledChange?(next.linkPreviewEnabled) }
    }

    private func notifyLinkPreview(old: UserSettings, new: UserSettings) {
        if old.linkPreviewEnabled != new.linkPreviewEnabled { onLinkPreviewEnabledChange?(new.linkPreviewEnabled) }
    }

    /// 多端合并：`updated_at` 新者胜；相同时以后到的为准（本机请求的返回与其回推内容一致）。
    /// 对方没有时间（从未保存过的默认值）只在本地也没有时间时采用。
    public nonisolated static func merged(current: UserSettings?, incoming: UserSettings) -> UserSettings {
        guard let current else { return incoming }
        switch (current.updatedAt, incoming.updatedAt) {
        case let (old?, new?): return new >= old ? incoming : current
        case (nil, _): return incoming
        case (_?, nil): return current
        }
    }

    /// 保存失败的回滚：只把本次改动、且当前值仍是乐观值的字段改回原值（期间被其它端的新值覆盖的不动）。
    public nonisolated static func rollback(
        current: UserSettings,
        optimistic: UserSettings,
        previous: UserSettings,
        patch: UserSettingsPatch
    ) -> UserSettings {
        var next = current
        func revert<Value: Equatable>(_ keyPath: WritableKeyPath<UserSettings, Value>, touched: Bool) {
            guard touched, current[keyPath: keyPath] == optimistic[keyPath: keyPath] else { return }
            next[keyPath: keyPath] = previous[keyPath: keyPath]
        }
        revert(\.lastSeenVisibility, touched: patch.lastSeenVisibility != nil)
        revert(\.phoneVisibility, touched: patch.phoneVisibility != nil)
        revert(\.friendRequestPolicy, touched: patch.friendRequestPolicy != nil)
        revert(\.discoverableByPhone, touched: patch.discoverableByPhone != nil)
        revert(\.readReceiptsEnabled, touched: patch.readReceiptsEnabled != nil)
        revert(\.notifyPrivate, touched: patch.notifyPrivate != nil)
        revert(\.notifyGroup, touched: patch.notifyGroup != nil)
        revert(\.notifyShowPreview, touched: patch.notifyShowPreview != nil)
        revert(\.linkPreviewEnabled, touched: patch.linkPreviewEnabled != nil)
        revert(\.groupInvitePolicy, touched: patch.groupInvitePolicy != nil)
        revert(\.translateReceiveAuto, touched: patch.translateReceiveAuto != nil)
        revert(\.translateKeepOriginal, touched: patch.translateKeepOriginal != nil)
        revert(\.translateTargetLang, touched: patch.translateTargetLang != nil)
        revert(\.translateSkipLangs, touched: patch.translateSkipLangs != nil)
        return next
    }
}

// MARK: - 会话分组规则

/// 分组编辑校验（与服务端 `services/chat_folders.rs` 一致）：名称去首尾空白后 1～24 个字符（按 Unicode 标量计，
/// 与 Rust `chars().count()` 相同）；图标最多 16 个字符；指定 / 排除会话各最多 200 个；每人最多 20 个未删除分组。
public enum V4ChatFolderRules {
    public static let nameMaxLength = 24
    public static let emojiMaxLength = 16
    public static let roomsMaxCount = 200
    public static let defaultMaxFolders = 20

    public enum Issue: Equatable, Sendable {
        case nameEmpty
        case nameTooLong
        case emojiTooLong
        case tooManyRooms
        case limitReached(Int)

        public var message: String {
            switch self {
            case .nameEmpty: RedCodeL10n.string("v4_folder_error_name_empty")
            case .nameTooLong: RedCodeL10n.format("v4_folder_error_name_long", V4ChatFolderRules.nameMaxLength)
            case .emojiTooLong: RedCodeL10n.string("v4_folder_error_emoji_long")
            case .tooManyRooms: RedCodeL10n.format("v4_folder_error_rooms", V4ChatFolderRules.roomsMaxCount)
            case .limitReached(let max): RedCodeL10n.format("v4_folder_limit_reached", max)
            }
        }
    }

    public static func trimmedName(_ name: String) -> String {
        name.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    public static func length(_ text: String) -> Int { text.unicodeScalars.count }

    public static func validate(_ draft: ChatFolderDraft) -> Issue? {
        let name = trimmedName(draft.name)
        if name.isEmpty { return .nameEmpty }
        if length(name) > nameMaxLength { return .nameTooLong }
        if let emoji = draft.emoji?.trimmingCharacters(in: .whitespacesAndNewlines), length(emoji) > emojiMaxLength {
            return .emojiTooLong
        }
        if draft.includeRoomIDs.count > roomsMaxCount || draft.excludeRoomIDs.count > roomsMaxCount { return .tooManyRooms }
        return nil
    }

    /// 能否再新建（软删除不计入）。
    public static func canCreate(existing: Int, max: Int) -> Bool { existing < max }

    /// 草稿没有任何包含条件：保存后等同“全部”（只受排除条件约束），编辑页给出提示。
    public static func hasNoInclusion(_ draft: ChatFolderDraft) -> Bool {
        draft.includeTypes.isEmpty && draft.includeRoomIDs.isEmpty
    }

    /// 包含类型（`include_types` 位标记）在编辑页的顺序。
    public static let includeOptions: [(ChatFolder.IncludeTypes, key: String, icon: String)] = [
        (.privateChats, "v4_folder_type_private", "user"),
        (.groups, "v4_folder_type_groups", "users"),
        (.unread, "v4_folder_type_unread", "mark_unread_mobile"),
        (.customers, "v4_folder_type_customers", "star"),
        (.muted, "v4_folder_type_muted", "mute"),
    ]

    /// 排除条件（`exclude_flags` 位标记）。
    public static let excludeOptions: [(ChatFolder.ExcludeFlags, key: String)] = [
        (.muted, "v4_folder_exclude_muted"),
        (.read, "v4_folder_exclude_read"),
        (.archived, "v4_folder_exclude_archived"),
    ]

    /// 分组行的说明（原型 `folderDesc`）：类型 · N 个指定会话 · 排除…；都没有时“未设置条件”。
    public static func summary(of draft: ChatFolderDraft) -> String {
        var parts: [String] = []
        let types = includeOptions.filter { draft.includeTypes.contains($0.0) }.map { RedCodeL10n.string($0.key) }
        if !types.isEmpty { parts.append(types.joined(separator: ", ")) }
        if !draft.includeRoomIDs.isEmpty { parts.append(RedCodeL10n.format("v4_folder_summary_chats", draft.includeRoomIDs.count)) }
        let excluded = excludeOptions.filter { draft.excludeFlags.contains($0.0) }.map { RedCodeL10n.string($0.key) }
        if !excluded.isEmpty || !draft.excludeRoomIDs.isEmpty {
            var items = excluded
            if !draft.excludeRoomIDs.isEmpty { items.append(RedCodeL10n.format("v4_folder_summary_chats", draft.excludeRoomIDs.count)) }
            parts.append(RedCodeL10n.format("v4_folder_summary_exclude", items.joined(separator: ", ")))
        }
        return parts.isEmpty ? RedCodeL10n.string("v4_folder_summary_none") : parts.joined(separator: " · ")
    }

    /// 排序：把 `source` 位置的分组移到 `destination`（`List.onMove` 语义），返回新顺序的 id。
    public static func moving(_ ids: [String], from source: IndexSet, to destination: Int) -> [String] {
        var result = ids
        let moving = source.sorted().map { result[$0] }
        for index in source.sorted(by: >) { result.remove(at: index) }
        let removedBefore = source.filter { $0 < destination }.count
        let target = min(max(destination - removedBefore, 0), result.count)
        result.insert(contentsOf: moving, at: target)
        return result
    }
}

public extension ChatFolder {
    /// 本地排序时改写 `position`（其余字段不变）。
    func withPosition(_ position: Int) -> ChatFolder {
        ChatFolder(
            id: id, name: name, emoji: emoji, includeTypes: includeTypes, includeRoomIDs: includeRoomIDs,
            excludeFlags: excludeFlags, excludeRoomIDs: excludeRoomIDs, position: position,
            createdAt: createdAt, updatedAt: updatedAt, deletedAt: deletedAt
        )
    }
}

// MARK: - 会话分组管理

/// 设置页“聊天分组”的增删改与排序：数据仍是会话列表的那一份（`ChatListController.folders`，含 WebSocket 合并），
/// 这里只负责调用接口并把结果合并回去，保证会话列表顶部的分组胶囊立即跟着变。
@MainActor
public final class V4ChatFolderManager: ObservableObject {
    public enum Failure: Equatable, Sendable {
        case invalid(V4ChatFolderRules.Issue)
        /// 分组已在其它设备删除（404 `40401`）：已刷新列表。
        case notFound
        /// 服务端没有分组接口（v3）。
        case unsupported
        case other(String)

        public var message: String {
            switch self {
            case .invalid(let issue): issue.message
            case .notFound: RedCodeL10n.string("v4_folder_error_gone")
            case .unsupported: RedCodeL10n.string("v4_settings_server_unsupported")
            case .other(let text): text
            }
        }
    }

    @Published public private(set) var isSaving = false

    public let listController: ChatListController
    private let api: (any ChatFolderManagementAPIService)?
    private let token: @MainActor () -> String?

    public init(
        listController: ChatListController,
        api: (any ChatFolderManagementAPIService)?,
        token: @escaping @MainActor () -> String?
    ) {
        self.listController = listController
        self.api = api
        self.token = token
    }

    public var folders: [ChatFolder] { V4ChatFolderFilter.sorted(listController.folders) }
    public var maxFolders: Int { listController.maxFolders }
    public var canCreate: Bool { V4ChatFolderRules.canCreate(existing: folders.count, max: maxFolders) }

    public func refresh() async {
        guard let token = token() else { return }
        await listController.refreshFolders(token: token)
    }

    /// 新建；成功返回 nil。
    public func create(_ draft: ChatFolderDraft) async -> Failure? {
        if !canCreate { return .invalid(.limitReached(maxFolders)) }
        if let issue = V4ChatFolderRules.validate(draft) { return .invalid(issue) }
        return await perform { api, token in
            let folder = try await api.createChatFolder(draft, token: token)
            self.listController.applyFoldersUpdate([folder])
        }
    }

    public func update(id: String, draft: ChatFolderDraft) async -> Failure? {
        if let issue = V4ChatFolderRules.validate(draft) { return .invalid(issue) }
        return await perform { api, token in
            let folder = try await api.updateChatFolder(id: id, draft: draft, token: token)
            self.listController.applyFoldersUpdate([folder])
        }
    }

    public func delete(id: String) async -> Failure? {
        await perform { api, token in
            let folder = try await api.deleteChatFolder(id: id, token: token)
            // 返回的是带 `deleted_at` 的记录；个别服务端没带时也按已删除处理。
            if folder.isDeleted {
                self.listController.applyFoldersUpdate([folder])
            } else {
                self.listController.replaceFolders(self.folders.filter { $0.id != id })
            }
        }
    }

    /// 排序（乐观）：先按新顺序改写位置并刷新会话列表，失败时恢复原顺序。
    public func move(from source: IndexSet, to destination: Int) async -> Failure? {
        let original = folders
        let orderedIDs = V4ChatFolderRules.moving(original.map(\.id), from: source, to: destination)
        guard orderedIDs != original.map(\.id) else { return nil }
        let byID = Dictionary(uniqueKeysWithValues: original.map { ($0.id, $0) })
        listController.replaceFolders(orderedIDs.enumerated().compactMap { byID[$0.element]?.withPosition($0.offset) })
        let failure = await perform { api, token in
            let saved = try await api.reorderChatFolders(ids: orderedIDs, token: token)
            if !saved.isEmpty { self.listController.replaceFolders(V4ChatFolderFilter.sorted(saved)) }
        }
        if failure != nil, failure != .notFound { listController.replaceFolders(original) }
        return failure
    }

    private func perform(
        _ body: @escaping (any ChatFolderManagementAPIService, String) async throws -> Void
    ) async -> Failure? {
        guard let api else { return .unsupported }
        guard let token = token() else { return .other(RedCodeL10n.string("v4_settings_save_failed")) }
        isSaving = true
        defer { isSaving = false }
        do {
            try await body(api, token)
            return nil
        } catch let failure as NetworkFailure {
            if failure.isChatFolderLimitReached { return .invalid(.limitReached(maxFolders)) }
            if failure.kind == .notFound, failure.serverCode != nil {
                await listController.refreshFolders(token: token)
                return .notFound
            }
            if failure.isMissingEndpoint { return .unsupported }
            return .other(RedCodeUserText.message(for: failure))
        } catch {
            return .other(RedCodeUserText.message(for: error))
        }
    }
}

// MARK: - 外观：聊天背景

/// 聊天背景（原型 `WALLS`）：经典纹样 + 4 种渐变 + 纯色。保存为 `ChatBackgroundPreference(kind: .preset, value: "v4_<id>")`，
/// 与 v3 的纯色预设共用同一份本机偏好（`ChatPreferencesStore`）；“经典”即默认值。
public enum V4ChatWallpaperOption: String, CaseIterable, Identifiable, Sendable {
    case classic
    case sky
    case mint
    case peach
    case violet
    case plain

    public var id: String { rawValue }
    public static let presetPrefix = "v4_"

    public var titleKey: String { "v4_wallpaper_\(rawValue)" }

    /// 头像渐变色号 1...7（原型 `--av-6/5/2/3`）。
    var avatarGradientIndex: Int? {
        switch self {
        case .sky: 6
        case .mint: 5
        case .peach: 2
        case .violet: 3
        case .classic, .plain: nil
        }
    }

    public var preference: ChatBackgroundPreference {
        self == .classic ? .default : ChatBackgroundPreference(kind: .preset, value: Self.presetPrefix + rawValue)
    }

    /// 读取保存的偏好：v4 预设返回对应项，默认返回经典，v3 纯色 / 自定义图片返回 nil（聊天页沿用 v3 画法）。
    public static func from(_ preference: ChatBackgroundPreference) -> V4ChatWallpaperOption? {
        switch preference.kind {
        case .default: return .classic
        case .customImage: return nil
        case .preset:
            guard let value = preference.value, value.hasPrefix(presetPrefix) else { return nil }
            return V4ChatWallpaperOption(rawValue: String(value.dropFirst(presetPrefix.count)))
        }
    }
}

// MARK: - 外观：字号

public extension V4FontScale {
    /// 外观页滑杆的档位序号（0...3）。
    var sliderIndex: Int { Self.allCases.firstIndex(of: self) ?? 1 }

    static func fromSlider(_ value: Double) -> V4FontScale {
        let index = min(max(Int(value.rounded()), 0), allCases.count - 1)
        return allCases[index]
    }
}
