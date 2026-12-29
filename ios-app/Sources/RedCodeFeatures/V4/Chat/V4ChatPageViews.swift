import SwiftUI

// v4 聊天页的外观部件（011 T027）：顶栏标题、输入胶囊。只负责外观，聊天页与快照共用。

/// 聊天顶栏中间的标题与副标题（原型 `.topbar .who`）：标题 --fs-md 600（静音时带图标），副标题 --fs-sm。
struct V4ChatHeaderTitle<Subtitle: View>: View {
    let title: String
    var isMuted = false
    @ViewBuilder let subtitle: () -> Subtitle

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 3) {
                Text(verbatim: title)
                    .font(theme.font(.md, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .lineLimit(1)
                    .truncationMode(.tail)
                    .accessibilityAddTraits(.isHeader)
                if isMuted {
                    V4Icon("mute", size: .xs).foregroundColor(theme.colors.textTertiary)
                }
            }
            subtitle()
        }
        .contentShape(Rectangle())
    }
}

/// 顶栏副标题文字：在线为主色，其余次要色。
struct V4ChatHeaderSubtitle: View {
    let text: String
    var isOnline = false

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text)
            .font(theme.font(.sm))
            .foregroundColor(isOnline ? theme.accent.accent : theme.colors.textSecondary)
            .lineLimit(1)
    }
}

/// 输入胶囊（原型 `.cinput.glass`）：最小高度 44、圆角 22、左 16 右 4；右侧内嵌 36pt 表情键（面板打开时为键盘图标）。
struct V4ComposerCapsule<Input: View>: View {
    var emojiActive = false
    var emojiDisabled = false
    let onEmoji: () -> Void
    @ViewBuilder let input: () -> Input

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(alignment: .bottom, spacing: 0) {
            input()
            Button(action: onEmoji) {
                V4Icon(emojiActive ? "keyboard" : "smile", size: .md)
                    .foregroundColor(emojiActive ? theme.accent.accent : theme.colors.icon)
                    .frame(width: 36, height: 36)
                    .contentShape(Circle())
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.92))
            .padding(.bottom, 4)
            .accessibilityLabel(RedCodeL10n.string("chat_emoji"))
            .accessibilityIdentifier("emoji-toggle")
            .disabled(emojiDisabled)
            .opacity(emojiDisabled ? 0.3 : 1)
        }
        .padding(.leading, 16)
        .padding(.trailing, 4)
        .frame(minHeight: 44)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 22, style: .continuous), style: .bar))
    }
}

/// 输入框的静态占位（离屏快照画不了平台输入框时使用）。
struct V4ComposerStaticInput: View {
    let text: String

    @Environment(\.v4Theme) private var theme

    var body: some View {
        Text(verbatim: text.isEmpty ? RedCodeL10n.string("v4_chat_input_placeholder") : text)
            .font(theme.font(.md))
            .foregroundColor(text.isEmpty ? theme.colors.textSecondary : theme.colors.text)
            .lineLimit(4)
            .frame(maxWidth: .infinity, minHeight: 44, alignment: .leading)
    }
}
