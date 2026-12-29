import Foundation
import RedCodeNetworking

/// 撤回占位胶囊（011 T052，原型 `render.js` 撤回分支）：
/// - 发送者自己撤回：本人看到“你撤回了一条消息”，他人看到“<发送者>撤回了一条消息”；
/// - 群主 / 管理员撤回他人消息：沿用“已被管理员撤回”；
/// - 其他删除原因（清空、为双方删除、删号清除等）：沿用“消息已删除”。
/// 本人在本会话刚撤回的纯文本消息，胶囊后显示“重新编辑”，点按把原文放回输入框（原文只在内存里，离开会话即失效）。
enum V4RecallNotice {
    enum Kind: Equatable {
        case byAdmin
        case bySelf
        case bySender(name: String)
        /// 发送者名为空：整句兜底“对方撤回了一条消息”（审查发现 12：借用句中用词在西 / 法 / 德句首会小写）。
        case bySomeone
        case deleted
    }

    static func kind(for message: ChatMessage, currentUserID: String, senderName: String) -> Kind {
        if message.recalledByAdmin || message.deletedReason == .recalledByAdmin { return .byAdmin }
        guard message.deletedReason == nil || message.deletedReason == .recalled else { return .deleted }
        if !currentUserID.isEmpty, message.senderID == currentUserID { return .bySelf }
        let name = senderName.trimmingCharacters(in: .whitespacesAndNewlines)
        return name.isEmpty ? .bySomeone : .bySender(name: name)
    }

    static func text(for kind: Kind) -> String {
        switch kind {
        case .byAdmin: RedCodeL10n.string("chat_message_recalled_by_admin")
        case .bySelf: RedCodeL10n.string("v4_recalled_by_you")
        case .bySender(let name): RedCodeL10n.format("v4_recalled_by_name", name)
        case .bySomeone: RedCodeL10n.string("v4_recalled_by_someone")
        case .deleted: RedCodeL10n.string("chat_message_deleted")
        }
    }

    /// “重新编辑”放回输入框后的内容（审查发现 3）：输入框为空（含只有空白）直接放入原文；
    /// 已有未发送的文字时追加在后面（换行分隔），不覆盖用户正在写的内容。
    static func reeditDraft(current: String, recalled: String) -> String {
        if current.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty { return recalled }
        let separator = current.hasSuffix("\n") ? "" : "\n"
        return current + separator + recalled
    }

    /// 撤回前记下可重新编辑的原文：只收纯文本（无附件、投票、贴纸、加密），去掉首尾空白后非空。
    static func reeditableText(_ message: ChatMessage) -> String? {
        guard !message.isDeleted, message.messageType == .text, message.attachments.isEmpty,
              message.pollID == nil, message.encryptionMetadata == nil,
              !message.parts.contains(where: { $0.attachment != nil }) else { return nil }
        let text = message.content.trimmingCharacters(in: .whitespacesAndNewlines)
        return text.isEmpty ? nil : message.content
    }
}
