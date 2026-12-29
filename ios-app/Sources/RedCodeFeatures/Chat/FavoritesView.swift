import SwiftUI
import RedCodeNetworking

/// 我的收藏（v4 外观，011 T031 收尾）：会话列表的“收藏夹”行与“我的”入口共用。原型的收藏夹是一个会话（`chat/saved`），
/// v3 的收藏是“收藏的消息”列表，这里沿用 v3 的数据与行为（点开跳到原消息、逐条移除），只换成 v4 分组列表外观。
public struct FavoritesView: View {
    @ObservedObject private var authController: AuthController
    @StateObject private var controller: FavoritesController
    private let chats: [ChatSummary]
    private let makeChatDetail: (ChatSummary, String?) -> AnyView
    @State private var openedRoute: SearchOpenRoute?
    @Environment(\.dismiss) private var dismiss
    /// 021：分栏时会话在右栏打开。
    @Environment(\.v4ChatPresenter) private var chatPresenter

    public init(
        authController: AuthController,
        controller: FavoritesController,
        chats: [ChatSummary],
        makeChatDetail: @escaping (ChatSummary, String?) -> AnyView
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        _controller = StateObject(wrappedValue: controller)
        self.chats = chats
        self.makeChatDetail = makeChatDetail
    }

    private var token: String? { authController.session?.token }

    public var body: some View {
        V4ContactsSubpage(title: RedCodeL10n.string("chat_favorites_title"), onBack: { dismiss() }, trailing: { EmptyView() }) {
            V4FavoritesContent(
                items: controller.favorites.map(item(for:)),
                isLoading: controller.isLoading,
                errorMessage: controller.errorMessage,
                removalError: controller.removalError,
                onOpen: open,
                onRemove: remove,
                onRetry: { Task { await refresh() } }
            )
        }
        .task { await refresh() }
        .redcodeNavigationDestination(item: $openedRoute.v4CompactOnly(chatPresenter)) { route in
            makeChatDetail(route.chat, route.messageID)
        }
        .v4ForwardsChatRoute($openedRoute, chat: { $0.chat }, messageID: { $0.messageID })
    }

    private func item(for favorite: FavoriteMessage) -> V4FavoriteItem {
        let chat = chats.first { $0.roomID == favorite.roomID }
        return V4FavoriteItem(
            id: favorite.messageID,
            title: chat.map { RedCodeUserText.localizedConversationName($0.displayName) } ?? RedCodeL10n.string("chat_favorite_message"),
            meta: "\(RedCodeL10n.string(ChatPresentation.favoriteTypeLabelKey(favorite.messageType))) · \(Self.timeText(favorite.favoritedAt))",
            preview: favorite.content.isEmpty ? RedCodeL10n.string("chat_favorite_deleted") : RedCodeUserText.localizedSummary(favorite.content),
            icon: V4FavoriteItem.icon(for: favorite.messageType),
            isRemoving: controller.removingIDs.contains(favorite.messageID)
        )
    }

    private func open(_ id: String) {
        guard let favorite = controller.favorites.first(where: { $0.messageID == id }) else { return }
        let chat = chats.first { $0.roomID == favorite.roomID }
        openedRoute = SearchOpenRoute(
            chat: chat ?? ChatSummary(
                roomID: favorite.roomID,
                displayName: favorite.content.isEmpty ? RedCodeL10n.string("chat_favorite_message") : favorite.content,
                roomType: .group,
                lastMessagePreview: favorite.content,
                lastMessageAt: favorite.favoritedAt
            ),
            messageID: favorite.messageID
        )
    }

    private func remove(_ id: String) {
        guard let token, let favorite = controller.favorites.first(where: { $0.messageID == id }) else { return }
        Task { await controller.remove(favorite, token: token) }
    }

    private func refresh() async {
        guard let token else { return }
        await controller.refresh(token: token)
    }

    static func timeText(_ date: Date?, now: Date = Date(), calendar: Calendar = .current) -> String {
        guard let date else { return "" }
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.dateFormat = "HH:mm"
        if calendar.isDate(date, inSameDayAs: now) {
            return RedCodeL10n.format("chat_today_at", formatter.string(from: date))
        }
        if let yesterday = calendar.date(byAdding: .day, value: -1, to: now), calendar.isDate(date, inSameDayAs: yesterday) {
            return RedCodeL10n.format("chat_yesterday_at", formatter.string(from: date))
        }
        formatter.dateFormat = "MM-dd HH:mm"
        return formatter.string(from: date)
    }
}

/// 收藏条目的显示模型。
struct V4FavoriteItem: Identifiable, Equatable {
    let id: String
    let title: String
    let meta: String
    let preview: String
    let icon: String
    var isRemoving = false

    /// 消息类型 → v4 图标（v3 用 SF Symbols，见 `ChatPresentation.favoriteTypeSymbol`）。
    static func icon(for messageType: String) -> String {
        switch messageType {
        case "file": "file"
        case "link": "link"
        case "image": "image"
        case "audio": "mic"
        case "video": "video"
        case "contact_card", "contact": "user"
        default: "bookmark"
        }
    }
}

struct V4FavoritesContent: View {
    let items: [V4FavoriteItem]
    let isLoading: Bool
    let errorMessage: String?
    let removalError: String?
    let onOpen: (String) -> Void
    let onRemove: (String) -> Void
    let onRetry: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            if let removalError {
                V4InlineNotice(text: removalError, isError: true, identifier: "favorites-removal-error")
                    .padding(.top, 8)
            }
            if isLoading && items.isEmpty {
                V4Loading().accessibilityIdentifier("favorites-loading")
            } else if let errorMessage {
                V4ErrorState(title: errorMessage, retry: onRetry).accessibilityIdentifier("favorites-error")
            } else if items.isEmpty {
                V4EmptyState(
                    icon: "bookmark",
                    title: RedCodeL10n.string("chat_favorites_empty"),
                    message: RedCodeL10n.string("chat_favorites_empty_hint")
                )
                .accessibilityIdentifier("favorites-empty")
            } else {
                Color.clear.frame(height: 8)
                V4Section {
                    ForEach(Array(items.enumerated()), id: \.element.id) { index, item in
                        row(item, separator: index > 0)
                    }
                }
                .accessibilityIdentifier("favorites-list")
            }
        }
    }

    private func row(_ item: V4FavoriteItem, separator: Bool) -> some View {
        HStack(alignment: .center, spacing: 12) {
            Button { onOpen(item.id) } label: {
                HStack(alignment: .top, spacing: 12) {
                    V4Icon(item.icon, size: .md)
                        .foregroundColor(theme.accent.accent)
                        .frame(width: 44, height: 44)
                        .background(Circle().fill(theme.accent.accentSoft))
                    VStack(alignment: .leading, spacing: 2) {
                        Text(verbatim: item.title)
                            .font(theme.font(.md, weight: .semibold))
                            .foregroundColor(theme.colors.text)
                            .lineLimit(1)
                        Text(verbatim: item.meta)
                            .font(theme.font(.xs))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(1)
                        Text(verbatim: item.preview)
                            .font(theme.font(.sm))
                            .foregroundColor(theme.colors.textSecondary)
                            .lineLimit(2)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    .frame(maxWidth: .infinity, alignment: .leading)
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            Button { onRemove(item.id) } label: {
                Text(verbatim: RedCodeL10n.string(item.isRemoving ? "chat_favorite_removing" : "chat_favorite_remove"))
                    .font(theme.font(.sm, weight: .medium))
                    .foregroundColor(theme.colors.danger)
                    .padding(.horizontal, 12)
                    .frame(height: 30)
                    .background(Capsule().fill(theme.colors.danger.opacity(0.1)))
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.95))
            .disabled(item.isRemoving)
            .accessibilityIdentifier("favorite-remove-\(item.id)")
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 70) }
        }
        .accessibilityIdentifier("favorite-\(item.id)")
    }
}
