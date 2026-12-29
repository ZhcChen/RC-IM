import SwiftUI
import RedCodeNetworking
import RedCodeStorage

// 019 FR-020～FR-022 / FR-030：私聊资料页（聊天信息）的静音时长、个人简介、本聊天自动翻译、
// 媒体 / 文件 / 链接 / 语音分段。原型 `ui-v4/mobile/pages/contacts.js` 的 `userView` 与 `chat.js` 的 `mute` 浮层。

/// 019 新能力的 App 级依赖，由 App 根经环境注入（资料页、聊天信息页等没有直接持有这些依赖的页面使用）。
public struct MessagingGapsEnvironment {
    public var api: (any MessagingGapsAPIService)?
    public var entitlements: EntitlementsController?
    /// 账号设置（自动翻译目标语言、不翻译的语言、发出翻译时保留原文等）；聊天页的翻译能力读取。
    public var userSettings: V4UserSettingsController?
    public var messageCache: (any MessageCacheStore)?
    public var mediaAPI: (any MediaAPIService)?
    public var attachmentCache: AttachmentFileCache?
    /// 会话列表与房间接口：联系人资料页按好友找到私聊会话，做静音时长与媒体分段（T048）。
    public var chatList: ChatListController?
    public var rooms: (any RoomAPIService)?

    public init(
        api: (any MessagingGapsAPIService)? = nil,
        entitlements: EntitlementsController? = nil,
        userSettings: V4UserSettingsController? = nil,
        messageCache: (any MessageCacheStore)? = nil,
        mediaAPI: (any MediaAPIService)? = nil,
        attachmentCache: AttachmentFileCache? = nil,
        chatList: ChatListController? = nil,
        rooms: (any RoomAPIService)? = nil
    ) {
        self.api = api
        self.entitlements = entitlements
        self.userSettings = userSettings
        self.messageCache = messageCache
        self.mediaAPI = mediaAPI
        self.attachmentCache = attachmentCache
        self.chatList = chatList
        self.rooms = rooms
    }

    /// 与某位用户的私聊会话（列表里已有时）；没有会话时为 nil，资料页不显示静音与媒体分段。
    @MainActor
    public func privateChat(with userID: String) -> ChatSummary? {
        chatList.flatMap { Self.privateChat(with: userID, in: $0.chats) }
    }

    public static func privateChat(with userID: String, in chats: [ChatSummary]) -> ChatSummary? {
        chats.first { $0.roomType == .privateChat && $0.friendUserID == userID }
    }

    public nonisolated(unsafe) static let empty = MessagingGapsEnvironment()
}

public struct MessagingGapsEnvironmentKey: EnvironmentKey {
    public nonisolated(unsafe) static var defaultValue = MessagingGapsEnvironment.empty
}

public extension EnvironmentValues {
    var redCodeMessagingGaps: MessagingGapsEnvironment {
        get { self[MessagingGapsEnvironmentKey.self] }
        set { self[MessagingGapsEnvironmentKey.self] = newValue }
    }
}

/// 观察可选的会话列表控制器（环境里可能没有），把当前会话交给内容。
struct V4ChatListReader<Content: View>: View {
    let controller: ChatListController?
    @ViewBuilder let content: ([ChatSummary]) -> Content

    var body: some View {
        if let controller {
            Observed(controller: controller, content: content)
        } else {
            content([])
        }
    }

    private struct Observed: View {
        @ObservedObject var controller: ChatListController
        let content: ([ChatSummary]) -> Content
        var body: some View { content(controller.chats) }
    }
}

// MARK: - 静音时长

enum V4MuteDurationOptions {
    static func title(_ duration: ChatMuteDuration) -> String {
        switch duration {
        case .oneHour: RedCodeL10n.string("v4_mute_1h")
        case .eightHours: RedCodeL10n.string("v4_mute_8h")
        case .oneDay: RedCodeL10n.string("v4_mute_1d")
        case .sevenDays: RedCodeL10n.string("v4_mute_7d")
        case .forever: RedCodeL10n.string("v4_mute_forever")
        }
    }

    /// “静音至 11月27日 09:00”；永久静音或未静音返回 nil。
    static func untilText(_ chat: ChatSummary, now: Date = Date()) -> String? {
        guard chat.notificationMode == .muted, let until = chat.mutedUntil, until > now else { return nil }
        let formatter = DateFormatter()
        formatter.locale = RedCodeL10n.effectiveLanguage.locale
        formatter.setLocalizedDateFormatFromTemplate("MMMd HH:mm")
        return RedCodeL10n.format("v4_muted_until", formatter.string(from: until))
    }
}

// MARK: - 媒体分段

/// 资料页分段（媒体 / 文件 / 链接 / 语音），按时间倒序分页；E2EE / relay_only 时只显示本设备已有内容并提示。
struct V4ChatMediaSection: View {
    @ObservedObject var controller: RoomMediaController
    let token: String?
    let mediaAPI: (any MediaAPIService)?
    let attachmentCache: AttachmentFileCache?

    @Environment(\.v4Theme) private var theme
    @Environment(\.openURL) private var openURL
    @State private var selection: RoomMediaKind = .media

    var body: some View {
        VStack(spacing: 0) {
            V4SegmentedControl(
                RoomMediaKind.allCases.map { V4SegmentItem(id: $0, title: Self.title($0)) },
                selection: $selection,
                style: .underline
            )
            .padding(.horizontal, 12)
            .accessibilityIdentifier("chat-info-media-tabs")
            if controller.source == .localOnly {
                Text(verbatim: RedCodeL10n.string("v4_media_local_only"))
                    .font(theme.font(.xs))
                    .foregroundColor(theme.colors.textSecondary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(EdgeInsets(top: 8, leading: 16, bottom: 0, trailing: 16))
                    .accessibilityIdentifier("chat-info-media-local-only")
            }
            content
                .padding(.top, 8)
        }
        .padding(.bottom, 16)
        .onChange(of: selection) { kind in Task { await controller.select(kind) } }
        .task { await controller.select(selection) }
    }

    static func title(_ kind: RoomMediaKind) -> String {
        RedCodeL10n.string("v4_media_tab_\(kind.rawValue)")
    }

    @ViewBuilder
    private var content: some View {
        if controller.items.isEmpty {
            if controller.isLoading {
                V4Spinner().padding(24)
            } else {
                Text(verbatim: RedCodeL10n.string("v4_media_empty_\(selection.rawValue)"))
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textTertiary)
                    .frame(maxWidth: .infinity)
                    .padding(28)
                    .accessibilityIdentifier("chat-info-media-empty")
            }
        } else if selection == .media {
            mediaGrid
        } else {
            V4Section {
                ForEach(Array(controller.items.enumerated()), id: \.element.id) { index, item in
                    listRow(item, separator: index > 0)
                }
            }
        }
        if controller.hasMore {
            Button(RedCodeL10n.string("v4_media_load_more")) { Task { await controller.loadMore() } }
                .font(theme.font(.sm, weight: .medium))
                .foregroundColor(theme.accent.accent)
                .padding(10)
                .accessibilityIdentifier("chat-info-media-more")
        }
    }

    private var mediaGrid: some View {
        let columns = Array(repeating: GridItem(.flexible(), spacing: 2), count: 3)
        return LazyVGrid(columns: columns, spacing: 2) {
            ForEach(controller.items) { item in
                GeometryReader { proxy in
                    if let part = part(for: item) {
                        AttachmentContentView(
                            part: part,
                            roomID: controller.roomID,
                            token: token,
                            mediaAPI: mediaAPI,
                            attachmentCache: attachmentCache,
                            resolveAttachment: nil,
                            resolveThumbnail: { attachment in
                                guard let key = attachment.thumbnailKey, !key.isEmpty,
                                      let mediaAPI, let attachmentCache, let token else { return nil }
                                if let cached = try await attachmentCache.resolve(objectKey: key) {
                                    return cached.fileURL
                                }
                                guard let url = try await mediaAPI.messageAttachmentDownloadURL(
                                    roomID: controller.roomID, key: key, token: token, expiresInSeconds: 600
                                ) else { return nil }
                                let data = try await mediaAPI.download(from: url)
                                return try await attachmentCache.save(
                                    objectKey: key, data: data, suggestedExtension: "jpg", mimeType: "image/jpeg"
                                ).fileURL
                            },
                            isSelf: false,
                            style: .tile(proxy.size)
                        )
                    }
                }
                .aspectRatio(1, contentMode: .fill)
                .clipped()
                .accessibilityIdentifier("chat-info-media-item")
            }
        }
        .padding(.horizontal, 2)
    }

    @ViewBuilder
    private func listRow(_ item: RoomMediaItem, separator: Bool) -> some View {
        if item.itemType == .link, let url = item.url {
            Button { if let target = URL(string: url) { openURL(target) } } label: {
                HStack(spacing: 12) {
                    V4Icon("link", size: .md)
                        .foregroundColor(theme.accent.accent)
                        .frame(width: 40, height: 40)
                        .background(RoundedRectangle(cornerRadius: 8).fill(theme.accent.accentSoft))
                    VStack(alignment: .leading, spacing: 2) {
                        Text(verbatim: item.linkPreview?.title ?? url)
                            .font(theme.font(.md, weight: .medium))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Text(verbatim: url)
                            .font(theme.font(.xs))
                            .foregroundColor(theme.accent.link)
                            .lineLimit(1)
                    }
                    Spacer(minLength: 0)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 8)
                .contentShape(Rectangle())
            }
            .buttonStyle(V4RowPressStyle())
            .overlay(alignment: .top) { separatorLine(separator) }
            .accessibilityIdentifier("chat-info-link-item")
        } else if let part = part(for: item) {
            HStack(spacing: 0) {
                AttachmentContentView(
                    part: part,
                    roomID: controller.roomID,
                    token: token,
                    mediaAPI: mediaAPI,
                    attachmentCache: attachmentCache,
                    resolveAttachment: nil,
                    resolveThumbnail: nil,
                    isSelf: false
                )
                Spacer(minLength: 0)
                if let date = item.createdAt {
                    Text(verbatim: date.formatted(date: .abbreviated, time: .omitted))
                        .font(theme.font(.xs))
                        .foregroundColor(theme.colors.textTertiary)
                }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 6)
            .overlay(alignment: .top) { separatorLine(separator) }
            .accessibilityIdentifier("chat-info-file-item")
        }
    }

    @ViewBuilder
    private func separatorLine(_ shows: Bool) -> some View {
        if shows { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
    }

    private func part(for item: RoomMediaItem) -> ChatMessagePart? {
        guard let attachment = item.attachment else { return nil }
        let type: ChatMessageType
        switch item.itemType {
        case .image: type = .image
        case .video: type = .video
        case .audio: type = .audio
        default: type = .file
        }
        return ChatMessagePart(position: item.position, partType: type, attachment: attachment)
    }
}

// MARK: - 本聊天自动翻译

/// 本聊天自动翻译（中文特供能力，按权益显示）：跟随账号 / 开启 / 关闭 + 对方语言。
struct V4RoomTranslationSection: View {
    let chat: ChatSummary
    let api: (any MessagingGapsAPIService)
    let token: String?
    let onSaved: (RoomTranslationPreference) -> Void

    @Environment(\.v4Theme) private var theme
    @State private var showsModes = false
    @State private var showsLanguages = false

    private var mode: RoomTranslationMode { RoomTranslationMode(rawValue: chat.translateMode) ?? .followAccount }

    var body: some View {
        V4Section {
            V4SettingsRow(
                RedCodeL10n.string("v4_auto_translate_room"),
                leading: .tinted("translate", .blue),
                trailing: .value(Self.title(mode), chevron: true),
                action: { showsModes = true }
            )
            .accessibilityIdentifier("chat-info-translate-mode")
            V4SettingsRow(
                RedCodeL10n.string("v4_auto_translate_peer_lang"),
                leading: .tinted("globe", .teal),
                trailing: .value(chat.translatePeerLang.flatMap(AutoTranslationLanguage.init(rawValue:)).map { RedCodeL10n.string($0.titleKey) }
                    ?? RedCodeL10n.string("v4_auto_translate_detect"), chevron: true),
                separator: true,
                action: { showsLanguages = true }
            )
            .accessibilityIdentifier("chat-info-translate-lang")
        }
        .v4ActionSheet(isPresented: $showsModes, title: RedCodeL10n.string("v4_auto_translate_room"), actions: RoomTranslationMode.allCases.map { option in
            V4SheetAction(Self.title(option)) { save(mode: option, peerLang: chat.translatePeerLang) }
        })
        .v4ActionSheet(isPresented: $showsLanguages, title: RedCodeL10n.string("v4_auto_translate_peer_lang"), actions:
            [V4SheetAction(RedCodeL10n.string("v4_auto_translate_detect")) { save(mode: mode, peerLang: nil) }]
                + AutoTranslationLanguage.allCases.map { language in
                    V4SheetAction(RedCodeL10n.string(language.titleKey)) { save(mode: mode, peerLang: language.rawValue) }
                }
        )
    }

    static func title(_ mode: RoomTranslationMode) -> String {
        switch mode {
        case .followAccount: RedCodeL10n.string("v4_auto_translate_room_follow")
        case .on: RedCodeL10n.string("v4_auto_translate_room_on")
        case .off: RedCodeL10n.string("v4_auto_translate_room_off")
        }
    }

    private func save(mode: RoomTranslationMode, peerLang: String?) {
        guard let token else { return }
        Task {
            if let saved = try? await api.updateTranslationPreference(
                RoomTranslationPreference(roomID: chat.roomID, mode: mode, peerLang: peerLang), token: token
            ) {
                onSaved(saved)
            }
        }
    }
}
