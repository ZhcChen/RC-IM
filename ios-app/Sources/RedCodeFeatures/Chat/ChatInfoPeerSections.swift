import SwiftUI
import RedCodeCore
import RedCodeNetworking

// 011 T048：私聊信息页（会话头像进入）补齐对方资料与操作——用户名 / 手机号（按对方隐私由服务端决定是否返回）、
// 举报、拉黑 / 移出黑名单、删除好友、删除聊天（可勾选同时为对方删除）。原型 `contacts.js` `userView` 与 `ct-more`。
// 只负责显示；数据来自 `UserCardController`（与联系人资料页同一套接口），动作由 `ChatInfoView` 实现。

/// 私聊信息页的对方资料与可用操作。
struct V4ChatInfoPeerModel: Equatable {
    /// 用户名（不带 @）；受限或为空时为 nil，不显示该行。
    var username: String?
    /// 已格式化手机号；服务端没给（不可见 / 旧服务端）时为 nil。
    var phone: String?
    var isFriend: Bool
    var isBlocked: Bool
    /// 对方已注销等情况下不能举报 / 拉黑（没有对方用户 ID）。
    var hasPeer: Bool
    var canDeleteChat: Bool
    var isSubmitting: Bool

    static func make(
        hasPeer: Bool,
        relation: ContactRelation,
        showsAccount: Bool,
        accountName: String,
        phone: String?,
        isBlocked: Bool,
        isSubmitting: Bool,
        canDeleteChat: Bool
    ) -> V4ChatInfoPeerModel {
        let trimmed = accountName.trimmingCharacters(in: .whitespacesAndNewlines)
        return V4ChatInfoPeerModel(
            username: hasPeer && showsAccount && !trimmed.isEmpty ? trimmed : nil,
            phone: hasPeer ? phone : nil,
            isFriend: hasPeer && relation == .friend,
            isBlocked: hasPeer && isBlocked,
            hasPeer: hasPeer,
            canDeleteChat: canDeleteChat,
            isSubmitting: isSubmitting
        )
    }
}

/// 用户名 / 手机号资料卡（点按复制，同联系人资料页）。
struct V4ChatInfoPeerIdentity: View {
    let model: V4ChatInfoPeerModel
    let onCopy: (_ value: String, _ label: String) -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        if model.username != nil || model.phone != nil {
            V4Section {
                if let username = model.username {
                    cell(value: "@\(username)", label: RedCodeL10n.string("v4_contacts_username"), link: true, separator: false,
                         identifier: "chat-info-username") { onCopy(username, RedCodeL10n.string("v4_contacts_username")) }
                }
                if let phone = model.phone {
                    cell(value: phone, label: RedCodeL10n.string("v4_contacts_phone"), link: false, separator: model.username != nil,
                         identifier: "chat-info-phone") { onCopy(phone, RedCodeL10n.string("v4_contacts_phone")) }
                }
            }
        }
    }

    private func cell(
        value: String, label: String, link: Bool, separator: Bool, identifier: String, action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            VStack(alignment: .leading, spacing: 1) {
                Text(verbatim: value)
                    .font(theme.font(.lg))
                    .foregroundColor(link ? theme.accent.link : theme.colors.text)
                    .lineLimit(1)
                Text(verbatim: label)
                    .font(theme.font(.sm))
                    .foregroundColor(theme.colors.textSecondary)
            }
            .padding(.vertical, 10)
            .padding(.horizontal, 14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .contentShape(Rectangle())
        }
        .buttonStyle(V4RowPressStyle())
        .overlay(alignment: .top) {
            if separator { Rectangle().fill(theme.colors.separator).frame(height: 1).padding(.leading, 14) }
        }
        .accessibilityIdentifier(identifier)
    }
}

/// 危险操作区：举报、拉黑 / 移出黑名单、删除好友、删除聊天。
struct V4ChatInfoPeerActions: View {
    struct Actions {
        var report: () -> Void = {}
        var block: () -> Void = {}
        var unblock: () -> Void = {}
        var deleteFriend: () -> Void = {}
        var deleteChat: () -> Void = {}
    }

    let model: V4ChatInfoPeerModel
    let actions: Actions

    var body: some View {
        V4Section {
            if model.canDeleteChat {
                V4SettingsRow(
                    RedCodeL10n.string("v4_chat_info_delete_chat"),
                    leading: .icon("trash"),
                    tone: .danger,
                    action: actions.deleteChat
                )
                .accessibilityIdentifier("chat-info-delete-chat")
            }
            if model.isFriend {
                V4SettingsRow(
                    RedCodeL10n.string("contacts_delete_friend"),
                    leading: .icon("user_minus"),
                    tone: .danger,
                    separator: model.canDeleteChat,
                    action: actions.deleteFriend
                )
                .accessibilityIdentifier("chat-info-delete-friend")
            }
            if model.hasPeer {
                if model.isBlocked {
                    V4SettingsRow(
                        RedCodeL10n.string("v4_contacts_unblock"),
                        leading: .icon("ct_block"),
                        tone: .accent,
                        separator: model.canDeleteChat || model.isFriend,
                        action: actions.unblock
                    )
                    .accessibilityIdentifier("chat-info-unblock")
                } else {
                    V4SettingsRow(
                        RedCodeL10n.string("contacts_block_user"),
                        leading: .icon("ct_block"),
                        tone: .danger,
                        separator: model.canDeleteChat || model.isFriend,
                        action: actions.block
                    )
                    .accessibilityIdentifier("chat-info-block")
                }
                V4SettingsRow(
                    RedCodeL10n.string("contacts_report"),
                    leading: .icon("ct_flag"),
                    tone: .danger,
                    separator: true,
                    action: actions.report
                )
                .accessibilityIdentifier("chat-info-report")
            }
        }
        .disabled(model.isSubmitting)
    }
}
