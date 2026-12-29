import SwiftUI
import RedCodeNetworking

/// 构造菜单动作列表（三端统一顺序：引用、复制、转发、收藏、翻译、已读详情、置顶、编辑、撤回/删除；失败消息首位“重试”）。
/// 纯函数，便于单测菜单可用性规则。
@MainActor
enum MessageSheetActionBuilder {
    struct Context {
        var message: ChatMessage
        var currentUserID: String
        var isGroup: Bool
        var isFavorited: Bool
        var canEdit: Bool
        var canForward: Bool
        var canFavorite: Bool
        var canTranslate: Bool
        var canCopy: Bool
        /// 群聊里按群主/管理员/成员置顶开关判定；私聊、收藏夹恒为 true。
        var canPin: Bool = true
        /// 群主/管理员撤回他人消息：群聊、他人消息且遵守角色矩阵（管理员不能撤回群主）时为 true。
        var canRecallOthers: Bool = false
    }

    /// 返回动作 id 序列（用于测试）与实际动作；`handlers` 提供各动作的回调。
    static func actionIDs(_ context: Context) -> [String] {
        var ids: [String] = []
        if context.message.status == .failed { ids.append("retry") }
        ids.append("quote")
        if context.canCopy { ids.append("copy") }
        if context.canForward { ids.append("forward") }
        if context.canFavorite { ids.append("favorite") }
        if context.canTranslate { ids.append("translate") }
        if canShowReads(context) { ids.append("reads") }
        if context.canPin { ids.append("pin") }
        if context.canEdit { ids.append("edit") }
        if context.message.senderID == context.currentUserID && !context.message.id.hasPrefix("local-") {
            ids.append("delete")
        } else if context.canRecallOthers && context.isGroup && !context.message.id.hasPrefix("local-")
                    && !context.message.isDeleted && context.message.senderID != context.currentUserID {
            ids.append("recall")
        }
        return ids
    }

    /// “已读详情”只给群聊里自己发出且已发送成功（服务端已分配 ID、未失败/发送中）的消息。
    static func canShowReads(_ context: Context) -> Bool {
        let message = context.message
        guard context.isGroup, message.senderID == context.currentUserID else { return false }
        guard !message.id.hasPrefix("local-"), !message.isDeleted else { return false }
        return message.status != .failed && message.status != .sending
    }
}

/// 消息菜单上排的快捷回应（v4 菜单见 `V4MessageMenu`；v3 底部菜单视图已删除，011 T031 收尾）。
enum MessageActionSheet {
    static let reactionKeys = ["👍", "❤️", "😂", "🎉", "😮", "😢"]
}

extension View {
    /// iOS 16+ 用自适应高度的底部面板；iOS 15 退回整页 sheet。
    @ViewBuilder
    func chatSheetDetentsFitContent() -> some View {
        #if os(iOS)
        if #available(iOS 16.0, *) {
            self.presentationDetents([.medium, .large])
        } else {
            self
        }
        #else
        self
        #endif
    }
}
