import SwiftUI
import RedCodeNetworking

// 019 FR-005 / FR-011 / FR-012 / FR-015：聊天页的“删除（仅自己）/ 撤回（双方）”拆分、多选删除与撤回、
// 按权益显示保留原文、对方操作提示、对方已注销时禁用输入。

extension ChatDetailView {
    // MARK: 保留原文

    /// 时间线展示用的消息：按权益可显示原文的已删除消息换成“保留原文”副本（只可复制、翻译、仅自己删除）。
    var timelineSourceMessages: [ChatMessage] {
        let policy = controller.retentionPolicy
        return controller.displayedMessages.map { message in
            message.isDeleted && policy.showsOriginal(message) ? message.revealedForRetention() : message
        }
    }

    /// 菜单浮层对应的消息（保留原文时用展示副本）。
    func menuMessage(withID id: String) -> ChatMessage? {
        guard let message = controller.message(withID: id) else { return nil }
        return message.isDeleted && controller.retentionPolicy.showsOriginal(message) ? message.revealedForRetention() : message
    }

    // MARK: 删除（仅自己）

    /// 打开删除确认框。
    func requestDelete(_ messages: [ChatMessage]) {
        let targets = messages.filter { V4MessageSelection.canDelete($0, currentUserID: currentUserID) }
        guard !targets.isEmpty else { return }
        pendingDeletion = targets
        deleteForPeer = false
        isDeleteConfirmPresented = true
    }

    var deletionConfirmation: MessageDeleteConfirmation {
        MessageDeleteConfirmation(
            messages: pendingDeletion,
            currentUserID: currentUserID,
            roomType: chat.roomType,
            peerName: chatTitle,
            peerAccountDeleted: liveChat.peerDeleted
        )
    }

    /// 浮层面板经绑定读取待删消息（浮层闭包捕获的是视图副本，直接读 @State 可能是旧值）。
    var deleteConfirmPanel: some View {
        V4MessageDeleteSheet(
            pending: $pendingDeletion,
            forPeer: $deleteForPeer,
            isPresented: $isDeleteConfirmPresented,
            currentUserID: currentUserID,
            roomType: chat.roomType,
            peerName: chatTitle,
            peerAccountDeleted: liveChat.peerDeleted,
            onConfirm: { targets, forPeer in performDelete(targets, forPeer: forPeer) }
        )
    }

    /// 执行删除：勾了“同时为对方删除”时撤回（双方不可见），否则仅自己删除；本地失败消息直接丢弃。
    func performDelete(_ messages: [ChatMessage], forPeer: Bool) {
        guard let token = authController.session?.token else { return }
        exitSelectionIfNeeded()
        let local = messages.filter { $0.id.hasPrefix("local-") }
        for message in local { controller.discardFailedMessage(messageID: message.id) }
        let remote = messages.filter { !$0.id.hasPrefix("local-") }
        guard !remote.isEmpty else { return }
        // 撤回占位（服务端已无内容）：不能再撤回；旧服务端上只做本地删除（审查发现 8）。
        let placeholders = remote.filter(\.isDeleted)
        let live = remote.filter { !$0.isDeleted }
        Task {
            do {
                if forPeer {
                    try await recallRemote(live, token: token)
                } else if controller.messagingGapsAPI != nil {
                    var removed = 0
                    if !placeholders.isEmpty {
                        removed += try await controller.hideMessages(
                            placeholders.map(\.id), localOnlyIfUnsupported: true, token: token
                        )
                    }
                    if !live.isEmpty { removed += try await controller.hideMessages(live.map(\.id), token: token) }
                    toastMessage = remote.count > 1 ? RedCodeL10n.format("v4_messages_deleted_toast", removed) : nil
                } else {
                    // 旧服务端没有“仅自己删除”：撤回占位只删本地；其余只能撤回自己的消息。
                    if !placeholders.isEmpty { _ = try await controller.hideMessages(placeholders.map(\.id), token: token) }
                    try await recallRemote(live.filter { $0.senderID == currentUserID }, token: token)
                }
            } catch {
                toastMessage = controller.errorMessage ?? RedCodeUserText.message(for: error)
            }
        }
    }

    // MARK: 撤回（双方）

    func requestRecall(_ messages: [ChatMessage]) {
        let targets = messages.filter { canRecall($0) }
        guard !targets.isEmpty else { return }
        if targets.count == 1 {
            recallConfirmMessageID = targets[0].id
        } else {
            pendingRecall = targets
        }
    }

    /// 能否撤回：自己已送达的消息；群主/管理员按角色矩阵撤回他人消息（管理员不能撤回群主）。
    func canRecall(_ message: ChatMessage) -> Bool {
        let others = GroupPolicy.canRecallOthersMessage(roomType: chat.roomType, policy: groupPolicy, senderID: message.senderID)
        return V4MessageSelection.canRecall(message, currentUserID: currentUserID, canRecallOthers: others)
    }

    /// 撤回单条：自己的消息双方撤回，他人消息为群主/管理员撤回（显示“已被管理员撤回”）。
    func recallSingle(_ message: ChatMessage) {
        if message.senderID == currentUserID {
            guard let token = authController.session?.token else { return }
            Task {
                do {
                    try await controller.deleteMessage(messageID: message.id, token: token)
                } catch {
                    toastMessage = controller.errorMessage ?? RedCodeUserText.message(for: error)
                }
            }
        } else {
            recall(message)
        }
    }

    /// 撤回胶囊“重新编辑”：原文放回输入框（编辑其它消息时先退出编辑态）；输入框已有文字时追加，不覆盖。
    func reeditRecalled(_ message: ChatMessage) {
        guard let text = controller.takeRecalledDraft(messageID: message.id) else { return }
        if messageActions.editingMessage != nil { messageActions.cancelEdit() }
        draftText = V4RecallNotice.reeditDraft(current: draftText, recalled: text)
    }

    func performRecall(_ messages: [ChatMessage]) {
        guard let token = authController.session?.token else { return }
        exitSelectionIfNeeded()
        Task {
            do {
                try await recallRemote(messages, token: token)
            } catch {
                toastMessage = controller.errorMessage ?? RedCodeUserText.message(for: error)
            }
        }
    }

    /// 多条走批量撤回接口（019），单条或旧服务端逐条撤回。
    private func recallRemote(_ messages: [ChatMessage], token: String) async throws {
        guard !messages.isEmpty else { return }
        if messages.count > 1, controller.messagingGapsAPI != nil {
            let result = try await controller.recallMessages(messages.map(\.id), token: token)
            toastMessage = result.skipped.isEmpty
                ? RedCodeL10n.format("v4_messages_recalled_toast", result.recalledIDs.count)
                : RedCodeL10n.format("v4_messages_recall_skipped", result.skipped.count)
            return
        }
        var failed = 0
        for message in messages {
            do {
                try await controller.deleteMessage(
                    messageID: message.id,
                    recalledByAdmin: message.senderID != currentUserID,
                    token: token
                )
            } catch {
                failed += 1
            }
        }
        if failed > 0 { toastMessage = RedCodeL10n.format("v4_messages_recall_skipped", failed) }
    }

    private func exitSelectionIfNeeded() {
        if selection != nil { exitSelection() }
    }

    // MARK: 提示条与输入区

    /// 私聊对方已注销（`/chats` 的 `peer_deleted`；会话打开期间收到 `friend_profile_updated` 占位或发送返回 40306 时即时切换）。
    var isPeerAccountDeleted: Bool {
        chat.roomType == .privateChat && (liveChat.peerDeleted || controller.peerAccountDeletedBySend)
    }

    /// 顶部常驻提示：对方已注销；或（开通权益时）对方删除了你 / 删除了聊天 / 清空了聊天记录。
    var chatNoticeText: String? {
        if isPeerAccountDeleted { return PeerAccountPresentation.bannerText }
        guard chat.roomType == .privateChat, controller.retentionPolicy.peerHistoryView else { return nil }
        let events = controller.peerEvents
        if events.removedByPeer { return RedCodeL10n.string("v4_retained_notice_removed") }
        switch events.events.last?.kind {
        case .chatDeleted?: return RedCodeL10n.string("v4_retained_notice_deleted")
        case .historyCleared?: return RedCodeL10n.string("v4_retained_notice_cleared")
        default: return nil
        }
    }

    @ViewBuilder
    var chatNoticeBar: some View {
        if let text = chatNoticeText {
            V4ChatNoticeBar(text: text, identifier: isPeerAccountDeleted ? "chat-peer-deleted-banner" : "chat-peer-events-banner")
        }
    }
}
