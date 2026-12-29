import SwiftUI
import RedCodeNetworking

// iPad / 宽窗口分栏（021 FR-010～014）：左栏是完整手机界面，右栏显示当前会话。
//
// - 外壳在分栏时注入 `v4ChatPresenter`；各“打开会话”入口先交给它（右栏打开），手机布局下它为 nil，行为不变。
// - 右栏根聊天页带 `v4SplitRootChatID`：隐藏“返回列表”，删除 / 退出时改为关闭右栏。

/// 右栏当前会话。`token` 每次打开递增，同一会话再次打开（如跳到另一条消息）也会重建聊天页。
@MainActor
public final class V4SplitChatSelection: ObservableObject {
    public struct Entry: Equatable {
        public let chat: ChatSummary
        public let focusMessageID: String?
        public let token: Int
    }

    @Published public private(set) var entry: Entry?
    private var nextToken = 0

    public init() {}

    public var chatID: String? { entry?.chat.roomID }

    public func open(_ chat: ChatSummary, focusMessageID: String? = nil) {
        nextToken += 1
        entry = Entry(chat: chat, focusMessageID: focusMessageID, token: nextToken)
    }

    public func close() {
        entry = nil
    }

    /// 布局切回手机时要在聊天 Tab 推入的会话（FR-014）；聊天列表页取走后置 nil。
    @Published public var compactHandoff: ChatSummary?

    /// 布局切回手机时取走当前会话（交给聊天 Tab 推入），右栏清空。
    public func takeForCompact() -> ChatSummary? {
        defer { entry = nil }
        return entry?.chat
    }
}

private struct V4SplitSelectionKey: EnvironmentKey {
    static let defaultValue: V4SplitChatSelection? = nil
}

public extension EnvironmentValues {
    /// 外壳的分栏选中状态（两种布局下都注入，用于布局切换时交接会话）。
    var v4SplitSelection: V4SplitChatSelection? {
        get { self[V4SplitSelectionKey.self] }
        set { self[V4SplitSelectionKey.self] = newValue }
    }
}

/// 分栏下“打开会话”的入口。手机布局为 nil。
public struct V4ChatPresenter: Sendable {
    public let selectedChatID: String?
    public let open: @Sendable @MainActor (ChatSummary, String?) -> Void
    public let close: @Sendable @MainActor () -> Void
    /// 右栏此刻显示的是该会话才关闭。读实时状态：异步操作完成时右栏可能已换成别的会话（`selectedChatID` 是快照）。
    public let closeIfShowing: @Sendable @MainActor (String) -> Void

    public init(
        selectedChatID: String?,
        open: @escaping @Sendable @MainActor (ChatSummary, String?) -> Void,
        close: @escaping @Sendable @MainActor () -> Void,
        closeIfShowing: (@Sendable @MainActor (String) -> Void)? = nil
    ) {
        self.selectedChatID = selectedChatID
        self.open = open
        self.close = close
        self.closeIfShowing = closeIfShowing ?? { roomID in
            if selectedChatID == roomID { close() }
        }
    }
}

private struct V4ChatPresenterKey: EnvironmentKey {
    static let defaultValue: V4ChatPresenter? = nil
}

private struct V4SplitRootChatIDKey: EnvironmentKey {
    static let defaultValue: String? = nil
}

public extension EnvironmentValues {
    /// 分栏时由外壳注入；非 nil 表示会话应在右栏打开。
    var v4ChatPresenter: V4ChatPresenter? {
        get { self[V4ChatPresenterKey.self] }
        set { self[V4ChatPresenterKey.self] = newValue }
    }

    /// 右栏根聊天页的会话 ID：聊天页据此隐藏“返回列表”、删除后关闭右栏（只对同一会话生效，右栏里再推入的页面不受影响）。
    var v4SplitRootChatID: String? {
        get { self[V4SplitRootChatIDKey.self] }
        set { self[V4SplitRootChatIDKey.self] = newValue }
    }
}

public extension Binding {
    /// 导航用的路由绑定：分栏时始终为 nil（不在左栏推入），手机布局原样读写。
    @MainActor
    func v4CompactOnly<Route>(_ presenter: V4ChatPresenter?) -> Binding<Route?> where Value == Route? {
        Binding<Route?>(
            get: { presenter == nil ? wrappedValue : nil },
            set: { wrappedValue = $0 }
        )
    }
}

public extension View {
    /// 把本页的会话路由在分栏时转交右栏：路由一旦有值（含手机布局切到分栏时已推入的会话）就交给 presenter 并清空。
    func v4ForwardsChatRoute<Route: Equatable>(
        _ route: Binding<Route?>,
        chat: @escaping (Route) -> ChatSummary,
        messageID: @escaping (Route) -> String? = { _ in nil }
    ) -> some View {
        modifier(V4ChatRouteForwarder(route: route, chat: chat, messageID: messageID))
    }
}

private struct V4ChatRouteForwarder<Route: Equatable>: ViewModifier {
    @Binding var route: Route?
    let chat: (Route) -> ChatSummary
    let messageID: (Route) -> String?
    @Environment(\.v4ChatPresenter) private var presenter

    func body(content: Content) -> some View {
        content
            .onAppear(perform: forward)
            .onChange(of: route) { _ in forward() }
            .onChange(of: presenter != nil) { _ in forward() }
    }

    private func forward() {
        guard let presenter, let current = route else { return }
        presenter.open(chat(current), messageID(current))
        route = nil
    }
}

// MARK: - 右栏

/// 右栏：当前会话的聊天页（自带导航栈，资料、群设置等子页在右栏内推入）；未选会话时显示占位。
public struct V4SplitChatPane: View {
    @ObservedObject private var selection: V4SplitChatSelection
    @ObservedObject private var chatListController: ChatListController
    private let makeChat: (ChatSummary, String?) -> AnyView

    @Environment(\.v4Theme) private var theme

    public init(
        selection: V4SplitChatSelection,
        chatListController: ChatListController,
        makeChat: @escaping (ChatSummary, String?) -> AnyView
    ) {
        _selection = ObservedObject(wrappedValue: selection)
        _chatListController = ObservedObject(wrappedValue: chatListController)
        self.makeChat = makeChat
    }

    public var body: some View {
        Group {
            if let entry = selection.entry {
                AppNavigationContainer {
                    makeChat(entry.chat, entry.focusMessageID)
                        .environment(\.v4SplitRootChatID, entry.chat.roomID)
                        .v4PageTransitions()
                }
                .id(entry.token)
            } else {
                V4SplitPlaceholder()
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(theme.colors.bg.ignoresSafeArea())
        // 会话从列表消失（删除、退出、被移出、解散）时关闭右栏；收藏夹等不在列表里的会话不受影响（打开时就不在列表）。
        .onChange(of: chatListController.chats.map(\.roomID)) { ids in
            guard let entry = selection.entry else { return }
            // 打开时列表还没加载到它（如冷启动点通知），之后出现在列表里也算“在列表”。
            if ids.contains(entry.chat.roomID) { listedAtOpen = true }
            if V4SplitChatPane.shouldClose(openedID: entry.chat.roomID, wasListed: listedAtOpen, nowListed: ids) {
                selection.close()
            }
        }
        .onAppear {
            updateListedAtOpen()
        }
        .onChange(of: selection.entry?.token) { _ in
            updateListedAtOpen()
        }
    }

    private func updateListedAtOpen() {
        listedAtOpen = selection.entry.map { entry in
            chatListController.chats.contains { $0.roomID == entry.chat.roomID }
        } ?? false
    }

    @State private var listedAtOpen = false

    /// 打开时在列表里、现在不在了 → 关闭。打开时就不在列表（收藏夹、搜索到的未加载会话）不关。
    static func shouldClose(openedID: String, wasListed: Bool, nowListed: [String]) -> Bool {
        wasListed && !nowListed.contains(openedID)
    }
}

struct V4SplitPlaceholder: View {
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 12) {
            V4Icon("chats", points: 44)
                .foregroundStyle(theme.colors.textTertiary)
            Text(RedCodeL10n.string("v4_split_select_chat"))
                .font(.system(size: 15))
                .foregroundStyle(theme.colors.textSecondary)
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("split-placeholder")
    }
}

/// 左右栏之间的细分隔线（与列表分隔线同色）。
public struct V4SplitDivider: View {
    @Environment(\.v4Theme) private var theme

    public init() {}

    public var body: some View {
        Rectangle()
            .fill(theme.colors.separator)
            .frame(width: 1 / 3 + 0.2)
            .ignoresSafeArea()
            .accessibilityHidden(true)
    }
}
