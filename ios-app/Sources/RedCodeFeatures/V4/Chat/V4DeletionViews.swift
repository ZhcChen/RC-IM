import SwiftUI
import RedCodeNetworking

// 019 删除 / 撤回 / 保留原文 / 已注销的 v4 部件（原型 `ui-v4/desktop/chat.js` 的 `dk-confirm` 删除确认、
// `ui-v4/mobile/chat.js` 的 `notice-bar` / `blocked-bar`）。

/// 底部确认面板：标题、说明、可选勾选项（“同时为 X 删除”）、取消与危险操作按钮。
struct V4ConfirmPanel: View {
    let title: String
    var message: String?
    var checkboxTitle: String?
    @Binding var isChecked: Bool
    let confirmTitle: String
    var danger = true
    let onConfirm: () -> Void
    let onCancel: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 14) {
            VStack(spacing: 6) {
                Text(verbatim: title)
                    .font(theme.font(.lg, weight: .semibold))
                    .foregroundColor(theme.colors.text)
                    .multilineTextAlignment(.center)
                if let message {
                    Text(verbatim: message)
                        .font(theme.font(.sm))
                        .foregroundColor(theme.colors.textSecondary)
                        .multilineTextAlignment(.center)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            if let checkboxTitle {
                Button {
                    isChecked.toggle()
                } label: {
                    HStack(spacing: 10) {
                        V4Check(isOn: isChecked)
                        Text(verbatim: checkboxTitle)
                            .font(theme.font(.md))
                            .foregroundColor(theme.colors.text)
                            .multilineTextAlignment(.leading)
                        Spacer(minLength: 0)
                    }
                    .padding(.horizontal, 14)
                    .frame(minHeight: 46)
                    .background(RoundedRectangle(cornerRadius: 12, style: .continuous).fill(theme.colors.bgSecondary))
                    .contentShape(Rectangle())
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.98))
                .accessibilityIdentifier("confirm-checkbox")
                .accessibilityAddTraits(isChecked ? [.isButton, .isSelected] : .isButton)
            }
            HStack(spacing: 10) {
                V4Button(RedCodeL10n.string("cancel"), kind: .secondary, size: .alert, action: onCancel)
                    .accessibilityIdentifier("confirm-cancel")
                V4Button(confirmTitle, kind: danger ? .danger : .primary, size: .alert, action: onConfirm)
                    .accessibilityIdentifier("confirm-ok")
            }
        }
        .padding(EdgeInsets(top: 20, leading: 18, bottom: 18, trailing: 18))
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 22, style: .continuous), style: .panel))
        .padding(.horizontal, 10)
        .padding(.bottom, 28)
    }
}

/// 会话顶部提示条（原型 `.notice-bar`）：信息图标 + 文案，如“对方已注销账号”“对方已删除你 · 历史消息仍保留”。
struct V4ChatNoticeBar: View {
    let text: String
    var icon = "info"
    var identifier = "chat-notice-bar"

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 8) {
            V4Icon(icon, size: .sm)
            Text(verbatim: text)
                .font(theme.font(.sm, weight: .medium))
                .lineLimit(2)
                .multilineTextAlignment(.leading)
            Spacer(minLength: 0)
        }
        .foregroundColor(theme.colors.textSecondary)
        .padding(.horizontal, 14)
        .padding(.vertical, 8)
        .frame(maxWidth: .infinity)
        .background(V4GlassBackground(Rectangle(), style: .bar))
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier(identifier)
    }
}

/// 输入区替代条（原型 `.blocked-bar`）：对方已注销等不能发送时，显示锁图标与原因。
struct V4ComposerBlockedBar: View {
    let text: String

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 8) {
            V4Icon("lock", size: .sm)
            Text(verbatim: text)
                .font(theme.font(.sm))
                .lineLimit(2)
            Spacer(minLength: 0)
        }
        .foregroundColor(theme.colors.textSecondary)
        .padding(.horizontal, 16)
        .frame(minHeight: 48)
        .background(V4GlassBackground(Capsule(), style: .bar))
        .padding(.horizontal, 12)
        .padding(.bottom, 10)
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("chat-composer-blocked")
    }
}

/// 保留原文旁的小标签（“已撤回 / 对方已删除聊天记录 / 对方已清空聊天记录”）。
struct V4RetainedTag: View {
    let label: RetainedMessageLabel
    let isOutgoing: Bool

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 4) {
            V4Icon("recall", points: 12)
            Text(verbatim: label.text)
                .font(theme.font(.xs, weight: .medium))
        }
        .foregroundColor(theme.colors.textSecondary)
        .padding(.horizontal, 8)
        .padding(.vertical, 3)
        .background(Capsule().fill(theme.colors.bg.opacity(0.85)))
        .frame(maxWidth: .infinity, alignment: isOutgoing ? .trailing : .leading)
        .accessibilityIdentifier("message-retained-tag")
    }
}

/// 消息删除确认（仅自己；私聊自己的消息可勾“同时为对方删除”）。待删消息与勾选状态经绑定读取。
struct V4MessageDeleteSheet: View {
    @Binding var pending: [ChatMessage]
    @Binding var forPeer: Bool
    @Binding var isPresented: Bool
    let currentUserID: String
    let roomType: ChatType
    let peerName: String?
    let peerAccountDeleted: Bool
    let onConfirm: ([ChatMessage], Bool) -> Void

    var body: some View {
        let confirmation = MessageDeleteConfirmation(
            messages: pending,
            currentUserID: currentUserID,
            roomType: roomType,
            peerName: peerName,
            peerAccountDeleted: peerAccountDeleted
        )
        V4ConfirmPanel(
            title: confirmation.title,
            message: confirmation.message,
            checkboxTitle: confirmation.checkboxTitle,
            isChecked: $forPeer,
            confirmTitle: RedCodeL10n.string("v4_chat_menu_delete_for_me"),
            onConfirm: {
                let targets = pending
                let both = forPeer && confirmation.offersDeleteForPeer
                isPresented = false
                onConfirm(targets, both)
            },
            onCancel: { isPresented = false }
        )
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("chat-delete-confirm")
    }
}

/// 删除聊天确认（私聊可勾“同时为对方删除”，群聊为“退出并删除”）。待删会话经绑定读取。
struct V4ChatDeleteSheet: View {
    @Binding var pending: [ChatSummary]
    @Binding var forPeer: Bool
    let multiTitle: String
    let onConfirm: ([ChatSummary], Bool) -> Void

    var body: some View {
        let single = pending.count == 1 ? pending.first.map(ChatDeleteConfirmation.init(chat:)) : nil
        V4ConfirmPanel(
            title: single?.title ?? multiTitle,
            message: single?.message ?? RedCodeL10n.string("chat_delete_conversation_message"),
            checkboxTitle: single?.checkboxTitle,
            isChecked: $forPeer,
            confirmTitle: single?.confirmTitle ?? RedCodeL10n.string("chat_delete"),
            onConfirm: {
                let targets = pending
                let both = forPeer
                pending = []
                forPeer = false
                onConfirm(targets, both)
            },
            onCancel: {
                pending = []
                forPeer = false
            }
        )
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("chat-delete-chat-confirm")
    }
}
