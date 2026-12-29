import SwiftUI

// 011 T046：连接状态提示（设计稿 `ui-v4/mobile/pages/chatlist.js` 标题 `.title.cl-conn`、`chat.js` 副标题 `small.conn`）。
// 规则见 `RealtimeConnectionState`（断网立即“等待网络…”，未鉴权持续 3 秒才“连接中…”，与 macOS 一致）。

extension RealtimeConnectionState {
    /// 提示文案；`hidden` 为 nil。
    var statusText: String? {
        switch self {
        case .hidden: nil
        case .connecting: RedCodeL10n.string("v4_connection_connecting")
        case .waitingForNetwork: RedCodeL10n.string("v4_connection_waiting_network")
        }
    }
}

/// 会话列表顶栏标题：有连接问题时换成“转圈 + 等待网络… / 连接中…”（`.title.cl-conn`，间距 8）。
struct V4ConnectionAwareTitle: View {
    @ObservedObject var indicator: RealtimeConnectionIndicator
    let title: String

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if let text = indicator.state.statusText {
            HStack(spacing: 8) {
                V4Spinner(size: 14, color: theme.colors.text)
                Text(verbatim: text)
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
            }
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(.isHeader)
            .accessibilityIdentifier("chats-connection-status")
        } else {
            V4TopBarTitle(title)
        }
    }
}

/// 会话页副标题：有连接问题时换成“转圈 + 文案”（`small.conn`，间距 6、转圈 11），否则显示原副标题。
struct V4ConnectionAwareSubtitle<Content: View>: View {
    @ObservedObject var indicator: RealtimeConnectionIndicator
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if let text = indicator.state.statusText {
            HStack(spacing: 6) {
                V4Spinner(size: 11, color: theme.colors.textSecondary)
                Text(verbatim: text)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
                    .lineLimit(1)
            }
            .accessibilityElement(children: .combine)
            .accessibilityIdentifier("chat-connection-status")
        } else {
            content()
        }
    }
}

/// 会话页副标题（D14）：对方正在输入时换成强调色“正在输入…”（`small.typing`），否则显示原副标题。
struct V4TypingAwareSubtitle<Content: View>: View {
    @ObservedObject var tracker: ChatTypingTracker
    let roomID: String
    let isGroup: Bool
    let nameFor: (String) -> String?
    @ViewBuilder let content: () -> Content

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if let text = ChatTypingText.subtitle(
            userIDs: tracker.typingUserIDs(roomID: roomID), isGroup: isGroup, nameFor: nameFor
        ) {
            Text(verbatim: text)
                .font(theme.font(.sm))
                .foregroundColor(theme.accent.accent)
                .lineLimit(1)
                .accessibilityIdentifier("chat-header-typing")
        } else {
            content()
        }
    }
}
