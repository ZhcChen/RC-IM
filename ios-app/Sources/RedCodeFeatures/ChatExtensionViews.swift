import SwiftUI
import RedCodeNetworking
import RedCodeStorage

/// 会话内 / 按条件搜索消息（v4 外观，011 T031 收尾，原为系统 `List` 表单）：关键词、会话与类型筛选、结果高亮、加载更多。
/// 搜索、索引与分页沿用 `MessageSearchController`。
public struct MessageSearchView: View {
    @ObservedObject private var authController: AuthController
    let chats: [ChatSummary]
    let initialRoomID: String?
    /// 好友备注（userID -> 备注）：结果里的发送者按 备注 > 昵称 > 账号 显示（V23-30）。
    let remarks: [String: String]
    @StateObject private var controller: MessageSearchController
    @State private var query = ""
    @State private var selectedRoomID = ""
    @State private var selectedMessageType = ""
    @Environment(\.dismiss) private var dismiss

    public init(
        authController: AuthController,
        chats: [ChatSummary],
        initialRoomID: String? = nil,
        remarks: [String: String] = [:],
        controller: MessageSearchController
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        self.chats = chats
        self.initialRoomID = initialRoomID
        self.remarks = remarks
        _controller = StateObject(wrappedValue: controller)
        _selectedRoomID = State(initialValue: initialRoomID ?? "")
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("chat_search_title"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4MessageSearchContent(
                query: $query,
                roomOptions: [V4MessageSearchContent.Option(id: "", title: RedCodeL10n.string("chat_search_all_rooms"))]
                    + chats.map { .init(id: $0.roomID, title: RedCodeUserText.localizedConversationName($0.displayName)) },
                selectedRoomID: $selectedRoomID,
                typeOptions: Self.typeOptions,
                selectedType: $selectedMessageType,
                isSearching: controller.isSearching,
                isIndexing: controller.isIndexing,
                errorMessage: controller.errorMessage,
                totalResults: controller.totalResults,
                results: controller.results.map { result in
                    V4SearchResultRow(
                        id: result.id,
                        title: result.roomName,
                        colorSeed: result.roomID,
                        time: Self.timeFormatter.string(from: result.timestamp),
                        line: RedCodeL10n.format(
                            "chat_search_result_line",
                            GroupPolicy.friendAwareSenderName(senderID: result.senderID, rawName: result.senderName, remarks: remarks),
                            result.displayText
                        ),
                        detail: [result.messageType, result.source].filter { !$0.isEmpty }.joined(separator: " · ")
                    )
                },
                hasMore: controller.hasMore,
                onSearch: runSearch,
                onLoadMore: {
                    Task {
                        await controller.loadMore(
                            query: query,
                            roomID: selectedRoomID.nilIfEmpty,
                            messageType: selectedMessageType.chatMessageType,
                            token: authController.session?.token
                        )
                    }
                }
            )
        }
        .task {
            controller.rebuildIndex(chats: chats)
        }
    }

    static let typeOptions: [V4MessageSearchContent.Option] = [
        .init(id: "", title: RedCodeL10n.string("chat_search_all_types")),
        .init(id: ChatMessageType.text.rawValue, title: RedCodeL10n.string("chat_type_text")),
        .init(id: ChatMessageType.image.rawValue, title: RedCodeL10n.string("chat_type_image")),
        .init(id: ChatMessageType.audio.rawValue, title: RedCodeL10n.string("chat_type_audio")),
        .init(id: ChatMessageType.video.rawValue, title: RedCodeL10n.string("chat_type_video")),
        .init(id: ChatMessageType.file.rawValue, title: RedCodeL10n.string("chat_type_file")),
        .init(id: ChatMessageType.mixed.rawValue, title: RedCodeL10n.string("chat_type_mixed")),
    ]

    private static let timeFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateStyle = .short
        formatter.timeStyle = .short
        return formatter
    }()

    private func runSearch() {
        Task {
            await controller.search(
                query: query,
                roomID: selectedRoomID.nilIfEmpty,
                messageType: selectedMessageType.chatMessageType,
                token: authController.session?.token
            )
        }
    }
}

struct V4MessageSearchContent: View {
    struct Option: Identifiable, Equatable {
        let id: String
        let title: String
    }

    @Binding var query: String
    let roomOptions: [Option]
    @Binding var selectedRoomID: String
    let typeOptions: [Option]
    @Binding var selectedType: String
    let isSearching: Bool
    let isIndexing: Bool
    let errorMessage: String?
    let totalResults: Int
    let results: [V4SearchResultRow]
    let hasMore: Bool
    let onSearch: () -> Void
    let onLoadMore: () -> Void

    @Environment(\.v4Theme) private var theme

    private var blank: Bool { query.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 8) {
                V4SearchField(RedCodeL10n.string("chat_search_content_hint"), text: $query)
                    .onSubmit(onSearch)
                V4Pill(title: RedCodeL10n.string("chat_search"), primary: true, busy: isSearching, action: onSearch)
                    .disabled(blank)
                    .opacity(blank ? 0.4 : 1)
                    .accessibilityIdentifier("message-search-submit")
            }
            .padding(.horizontal, 16)
            .padding(.top, 4)
            .padding(.bottom, 12)
            V4Section(footer: RedCodeL10n.string(isIndexing ? "chat_search_indexing" : "chat_search_footer")) {
                picker(RedCodeL10n.string("chat_search_filter_room"), options: roomOptions, selection: $selectedRoomID, separator: false)
                picker(RedCodeL10n.string("chat_search_filter_type"), options: typeOptions, selection: $selectedType, separator: true)
            }
            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "message-search-error")
            }
            if results.isEmpty {
                V4EmptyState(
                    icon: "search",
                    title: RedCodeL10n.string("chat_search_no_results"),
                    message: RedCodeL10n.string(blank ? "chat_search_enter_keyword" : "chat_search_no_match")
                )
                .accessibilityIdentifier("message-search-empty")
            } else {
                V4SearchResultsSection(
                    title: RedCodeL10n.format("chat_search_results_header", totalResults),
                    results: results,
                    query: query,
                    hasMore: hasMore,
                    onOpen: { _ in },
                    onLoadMore: onLoadMore
                )
            }
        }
    }

    private func picker(_ label: String, options: [Option], selection: Binding<String>, separator: Bool) -> some View {
        let current = options.first { $0.id == selection.wrappedValue }?.title ?? options.first?.title ?? ""
        return Menu {
            ForEach(options) { option in
                Button(option.title) { selection.wrappedValue = option.id }
            }
        } label: {
            V4SettingsRow(label, trailing: .value(current, chevron: true), separator: separator)
        }
        .buttonStyle(.plain)
    }
}

/// 聊天设置（v4 外观，原型 `settings/chat` 的分组版式，011 T031 收尾）：从私聊“聊天信息”进入。
/// 项目沿用 v3：聊天背景、自动下载媒体、我的贴纸、消息保留期限、清除缓存、清除本地聊天记录（二次确认）。
public struct ChatSettingsView: View {
    @ObservedObject private var authController: AuthController
    @StateObject private var settingsController: ChatSettingsController
    @StateObject private var stickerController: EmojiStickerController
    @State private var confirmClearHistory = false
    @State private var route: V4ChatSettingsContent.Route?
    @Environment(\.dismiss) private var dismiss

    public init(
        authController: AuthController,
        settingsController: ChatSettingsController,
        stickerController: EmojiStickerController
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _settingsController = StateObject(wrappedValue: settingsController)
        _stickerController = StateObject(wrappedValue: stickerController)
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("chat_settings_title"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4ChatSettingsContent(
                backgroundLabel: RedCodeL10n.string(settingsController.background == .default ? "follow_current_theme" : "chat_background_custom"),
                autoDownload: Binding(
                    get: { settingsController.autoDownloadMedia },
                    set: { settingsController.setAutoDownloadMedia($0) }
                ),
                cacheLabel: settingsController.isWorking
                    ? RedCodeL10n.string("media_clearing")
                    : formatCacheBytes(settingsController.cacheSizeBytes),
                message: settingsController.cacheMessage,
                errorMessage: settingsController.errorMessage,
                onOpen: { route = $0 },
                onClearCache: { Task { await settingsController.clearAllCaches() } },
                onClearHistory: { confirmClearHistory = true }
            )
        }
        .redcodeNavigationDestination(item: $route) { route in
            switch route {
            case .background:
                ChatBackgroundSettingsView(controller: settingsController)
            case .stickers:
                MyStickersView(flow: StickerFlow(stickers: stickerController) { authController.session?.token })
            }
        }
        .alert(
            Text(verbatim: RedCodeL10n.string("clear_local_chat_history")),
            isPresented: $confirmClearHistory
        ) {
            Button(RedCodeL10n.string("delete"), role: .destructive) {
                Task { await settingsController.clearChatHistory() }
            }
            Button(RedCodeL10n.string("cancel"), role: .cancel) {}
        } message: {
            Text(verbatim: RedCodeL10n.string("clear_local_chat_history_warning"))
        }
        .task {
            await settingsController.load()
        }
    }
}

struct V4ChatSettingsContent: View {
    enum Route: String, Identifiable, Hashable {
        case background
        case stickers
        var id: String { rawValue }
    }

    let backgroundLabel: String
    @Binding var autoDownload: Bool
    let cacheLabel: String
    let message: String?
    let errorMessage: String?
    let onOpen: (Route) -> Void
    let onClearCache: () -> Void
    let onClearHistory: () -> Void

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("chat_display_media")) {
                V4SettingsRow(
                    RedCodeL10n.string("chat_background"),
                    leading: .tinted("image", .teal),
                    trailing: .value(backgroundLabel, chevron: true)
                ) { onOpen(.background) }
                .accessibilityIdentifier("chat-settings-background")
                V4SettingsRow(
                    RedCodeL10n.string("auto_download_media"),
                    subtitle: RedCodeL10n.string("auto_download_media_description"),
                    leading: .tinted("download", .blue),
                    trailing: .toggle($autoDownload),
                    separator: true
                )
                .accessibilityIdentifier("chat-settings-auto-download")
                V4SettingsRow(
                    RedCodeL10n.string("my_stickers"),
                    subtitle: RedCodeL10n.string("my_stickers_description"),
                    leading: .tinted("sticker", .orange),
                    trailing: .chevron,
                    separator: true
                ) { onOpen(.stickers) }
                .accessibilityIdentifier("chat-settings-stickers")
            }
            V4Section(RedCodeL10n.string("message_storage")) {
                V4SettingsRow(
                    RedCodeL10n.string("message_retention"),
                    leading: .tinted("clock", .gray),
                    trailing: .value(RedCodeL10n.string("message_retention_unconfigured"), chevron: false)
                )
                V4SettingsRow(
                    RedCodeL10n.string("clear_cache"),
                    leading: .tinted("data", .indigo),
                    trailing: .value(cacheLabel, chevron: false),
                    separator: true,
                    action: onClearCache
                )
                .accessibilityIdentifier("chat-settings-clear-cache")
                V4SettingsRow(
                    RedCodeL10n.string("clear_local_chat_history"),
                    leading: .tinted("trash", .red),
                    tone: .danger,
                    separator: true,
                    action: onClearHistory
                )
                .accessibilityIdentifier("chat-settings-clear-history")
            }
            if let message {
                V4InlineNotice(text: message, identifier: "chat-settings-message")
            }
            if let errorMessage {
                V4InlineNotice(text: errorMessage, isError: true, identifier: "chat-settings-error")
            }
        }
    }
}

/// 聊天背景（v3 纯色预设，v4 外观）：预览 + 色块网格，选中即保存。v4 的 6 种背景在“外观”页，这里保留 v3 预设的行为。
public struct ChatBackgroundSettingsView: View {
    @StateObject private var controller: ChatSettingsController
    @Environment(\.dismiss) private var dismiss

    public init(controller: ChatSettingsController) {
        _controller = StateObject(wrappedValue: controller)
    }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("chat_background"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4ChatBackgroundContent(selected: controller.background) { preference in
                Task { await controller.saveBackground(preference) }
            }
        }
        .task {
            await controller.load()
        }
    }
}

struct V4ChatBackgroundContent: View {
    let selected: ChatBackgroundPreference
    let onSelect: (ChatBackgroundPreference) -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            Color.clear.frame(height: 8)
            V4Section(RedCodeL10n.string("chat_background_preview")) {
                ZStack {
                    selectedColor
                    VStack(spacing: 10) {
                        Text(verbatim: RedCodeL10n.string("chat_background_preview_bubble"))
                            .font(theme.chatFont)
                            .foregroundColor(theme.bubbleText(outgoing: true))
                            .padding(.horizontal, 14)
                            .padding(.vertical, 8)
                            .background(RoundedRectangle(cornerRadius: 18, style: .continuous).fill(theme.accent.bubbleOut))
                        Text(verbatim: RedCodeL10n.string("chat_background_preview_hint"))
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                    }
                }
                .frame(height: 160)
            }
            V4Section(RedCodeL10n.string("chat_background_solid")) {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 12), count: 4), spacing: 12) {
                    ForEach(chatBackgroundPresets) { preset in
                        Button { onSelect(preset.preference) } label: {
                            RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                                .fill(color(for: preset))
                                .frame(height: 56)
                                .overlay {
                                    if preset.preference == selected {
                                        V4Icon("check", size: .sm)
                                            .foregroundColor(.white)
                                            .frame(width: 24, height: 24)
                                            .background(Circle().fill(theme.accent.accent))
                                    }
                                }
                                .overlay(
                                    RoundedRectangle(cornerRadius: V4Tokens.Radius.md, style: .continuous)
                                        .stroke(preset.preference == selected ? theme.accent.accent : theme.colors.separator,
                                                lineWidth: preset.preference == selected ? 2 : 1)
                                )
                        }
                        .buttonStyle(V4PressScaleStyle(scale: 0.95))
                        .accessibilityLabel(Text(verbatim: preset.id))
                        .accessibilityAddTraits(preset.preference == selected ? .isSelected : [])
                        .accessibilityIdentifier("chat-background-\(preset.id)")
                    }
                }
                .padding(14)
            }
        }
    }

    /// “默认”跟随当前主题（深色下为深色底），其它预设沿用 v3 色值。
    private func color(for preset: ChatBackgroundPreset) -> Color {
        preset.id == "default" ? theme.colors.bg : preset.color
    }

    private var selectedColor: Color {
        chatBackgroundPresets.first { $0.preference == selected }.map(color(for:)) ?? theme.colors.bg
    }
}

private struct ChatBackgroundPreset: Identifiable {
    let id: String
    let color: Color

    var preference: ChatBackgroundPreference {
        id == "default" ? .default : ChatBackgroundPreference(kind: .preset, value: id)
    }
}

private let chatBackgroundPresets: [ChatBackgroundPreset] = [
    ChatBackgroundPreset(id: "default", color: .white),
    ChatBackgroundPreset(id: "gray", color: Color(red: 0.96, green: 0.96, blue: 0.96)),
    ChatBackgroundPreset(id: "blue", color: Color(red: 0.91, green: 0.96, blue: 0.99)),
    ChatBackgroundPreset(id: "yellow", color: Color(red: 1.0, green: 0.97, blue: 0.88)),
    ChatBackgroundPreset(id: "green", color: Color(red: 0.91, green: 0.97, blue: 0.91)),
    ChatBackgroundPreset(id: "pink", color: Color(red: 0.99, green: 0.91, blue: 0.94)),
    ChatBackgroundPreset(id: "purple", color: Color(red: 0.96, green: 0.92, blue: 0.98)),
    ChatBackgroundPreset(id: "cyan", color: Color(red: 0.9, green: 0.98, blue: 0.99)),
]

public extension ChatBackgroundPreference {
    var swiftUIColor: Color {
        guard kind == .preset, let value else {
            return .white
        }
        return chatBackgroundPresets.first { $0.id == value }?.color ?? .white
    }
}

private extension String {
    var nilIfEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }

    var chatMessageType: ChatMessageType? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else {
            return nil
        }
        return ChatMessageType(knownRawValue: trimmed)
    }
}
