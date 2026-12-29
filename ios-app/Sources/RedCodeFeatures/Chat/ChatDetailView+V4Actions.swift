import SwiftUI
import RedCodeNetworking

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

// 聊天页 v4 交互（011 T027 第二部分 2a）：长按菜单浮层、多选、会话内搜索、媒体预览去向。
// 动作本身沿用现有实现（`ChatDetailView+Actions`、各 Controller）。

extension ChatDetailView {
    // MARK: 长按菜单

    /// 撤回占位也能长按，菜单只有“删除（仅自己）”，用于从时间线清掉撤回提示（011 T052）。
    func openActions(for message: ChatMessage) {
        guard selection == nil else { return }
        #if canImport(UIKit)
        UIImpactFeedbackGenerator(style: .medium).impactOccurred()
        #endif
        menuReadStack = nil
        withAnimation(V4Motion.eased(0.18)) { actionSheetMessageID = message.id }
        Task {
            await refreshPinPolicy()
            await translation.refreshAvailability(token: authController.session?.token)
        }
        loadMenuReadStack(for: message)
    }

    func closeMenu() {
        withAnimation(V4Motion.eased(0.18)) { actionSheetMessageID = nil }
    }

    /// 群聊本人已发出的消息：拉已读名单，菜单项显示“N 人已读”与最多 5 个头像。
    private func loadMenuReadStack(for message: ChatMessage) {
        guard chat.roomType == .group, message.senderID == currentUserID,
              !message.id.hasPrefix("local-"), message.status != .failed, message.status != .sending,
              let chatServices, let rooms = chatServices.rooms,
              let token = authController.session?.token else { return }
        let reads = MessageReadsController(
            api: chatServices.actions,
            loadMembers: { roomID, token in try await rooms.listMembers(roomID: roomID, token: token) },
            roomID: chat.roomID,
            messageID: message.id,
            senderID: message.senderID
        )
        Task {
            await reads.refresh(token: token)
            // 名单受限（大群/超过 7 天）时不显示“暂无人已读”，菜单项保持默认标题“已读详情”。
            guard actionSheetMessageID == message.id, reads.errorMessage == nil, !reads.isRestricted else { return }
            menuReadStack = V4ReadStackModel(readers: reads.readUsers)
        }
    }

    func menuContext(for message: ChatMessage) -> V4MessageMenuContext {
        V4MessageMenuContext(
            message: message,
            currentUserID: currentUserID,
            roomType: chat.roomType,
            isFavorited: messageActions.isFavorited(message),
            canCopy: messageActions.copyText(message) != nil,
            canForward: chatServices != nil && messageActions.canForward(message),
            canFavorite: chatServices != nil && messageActions.canFavorite(message),
            canTranslate: translation.canOffer(message),
            translationState: V4TranslationMenuState.resolve(translation.translation(for: message)),
            canPin: canPinMessages,
            canEdit: !message.isRetainedReveal && messageActions.canEdit(message, currentUserID: currentUserID),
            canRecallOthers: GroupPolicy.canRecallOthersMessage(
                roomType: chat.roomType, policy: groupPolicy, senderID: message.senderID
            )
        )
    }

    func messageMenu(for message: ChatMessage) -> some View {
        V4MessageMenuOverlay(
            isOutgoing: message.senderID == currentUserID,
            // 019 FR-012：保留原文只可复制、翻译、仅自己删除，不能表态。
            reactions: message.isRetainedReveal || message.isDeleted ? [] : MessageActionSheet.reactionKeys,
            entries: menuEntries(for: message),
            avatarContext: avatarContext,
            onReaction: { toggleReaction(message, reactionKey: $0) },
            onDismiss: closeMenu
        ) {
            previewBubble(message)
        }
    }

    func menuEntries(for message: ChatMessage) -> [V4MessageMenuEntry] {
        var entries: [V4MessageMenuEntry] = []
        for item in V4MessageMenuBuilder.items(menuContext(for: message)) {
            entries.append(menuEntry(item, message: message))
            // 正文链接的“复制链接”紧跟“复制”（沿用 v3 长按菜单能力；SwiftUI 文本链接本身没有长按菜单）。
            if item == .copy {
                let links = Self.copyableLinks(in: message)
                for link in links {
                    entries.append(V4MessageMenuEntry(
                        id: "copy-link-\(link)",
                        icon: "link",
                        title: links.count > 1
                            ? "\(RedCodeL10n.string("chat_entity_copy_link")): \(link)"
                            : RedCodeL10n.string("chat_entity_copy_link")
                    ) {
                        MessageEntityOpener.copy(link)
                        toastMessage = RedCodeL10n.string("chat_copied")
                    })
                }
            }
        }
        return entries
    }

    private func menuEntry(_ item: V4MessageMenuItem, message: ChatMessage) -> V4MessageMenuEntry {
        switch item {
        case .retry:
            return V4MessageMenuEntry(item: item) { resend(message) }
        case .reply:
            return V4MessageMenuEntry(item: item) { controller.quoteMessage(messageID: message.id) }
        case .copy:
            return V4MessageMenuEntry(item: item) { copy(message) }
        case .forward:
            return V4MessageMenuEntry(item: item) { route = .forward(ChatForwardRoute(messages: [message])) }
        case .favorite, .unfavorite:
            return V4MessageMenuEntry(item: item) { toggleFavorite(message) }
        case .translate:
            return V4MessageMenuEntry(item: item) {
                // 可用性查询失败时入口仍在：提示暂不可用并后台重查一次，而不是静默无反应。
                if translation.availabilityCheckFailed, !translation.available {
                    toastMessage = RedCodeL10n.string("chat_translation_service_unavailable")
                    let token = authController.session?.token
                    Task { await translation.refreshAvailability(token: token, force: true) }
                } else {
                    translatePickerMessageID = message.id
                }
            }
        case .hideTranslation, .showTranslation:
            return V4MessageMenuEntry(item: item) { translation.toggleCollapsed(messageID: message.id) }
        case .reads:
            return V4MessageMenuEntry(item: item, title: menuReadStack?.label, readStack: menuReadStack) {
                route = .reads(ChatMessagePushRoute(message: message))
            }
        case .readTime:
            return V4MessageMenuEntry(item: item) { route = .reads(ChatMessagePushRoute(message: message)) }
        case .pin:
            return V4MessageMenuEntry(item: item) { pin(message, pinned: true) }
        case .unpin:
            return V4MessageMenuEntry(item: item) { pin(message, pinned: false) }
        case .edit:
            return V4MessageMenuEntry(item: item) {
                // 发送前翻译开启且这条是译文：预填发送人原文，保存时按当前输入重新翻译（不套娃）。
                let prefill = message.originalText != nil
                    && SendTranslationPolicy.isActive(tier: sendTranslationTier, optionalOn: sendTranslation.optionalOn)
                messageActions.startEdit(message, currentUserID: currentUserID, prefillOriginal: prefill)
            }
        case .select:
            return V4MessageMenuEntry(item: item) { enterSelection(with: message) }
        case .recall:
            return V4MessageMenuEntry(item: item) { recallConfirmMessageID = message.id }
        case .delete:
            return V4MessageMenuEntry(item: item) { deleteOrDiscard(message) }
        }
    }

    /// 删除（仅自己）：本地未发出的失败消息直接丢弃；已发出的先确认（私聊自己的消息可勾“同时为对方删除”）。
    func deleteOrDiscard(_ message: ChatMessage) {
        if message.id.hasPrefix("local-") {
            controller.discardFailedMessage(messageID: message.id)
        } else {
            requestDelete([message])
        }
    }

    // MARK: 多选

    func enterSelection(with message: ChatMessage) {
        var next = V4MessageSelection()
        next.toggle(message)
        searchState = nil
        withAnimation(V4Motion.eased(0.2)) { selection = next }
    }

    func exitSelection() {
        withAnimation(V4Motion.eased(0.2)) { selection = nil }
    }

    func selectionActions(_ selection: V4MessageSelection) -> V4MessageSelection.Actions {
        let picked = selection.selected(in: controller.displayedMessages)
        var actions = V4MessageSelection.actions(
            for: picked,
            currentUserID: currentUserID,
            canForward: { chatServices != nil && messageActions.canForward($0) },
            copyText: { messageActions.copyText($0) }
        )
        actions.recall = !picked.isEmpty && picked.allSatisfy(canRecall)
        return actions
    }

    func recallSelection() {
        guard let selection else { return }
        requestRecall(selection.selected(in: timelineSourceMessages))
    }

    func forwardSelection() {
        guard let selection else { return }
        let picked = selection.selected(in: controller.displayedMessages)
        guard !picked.isEmpty else { return }
        route = .forward(ChatForwardRoute(messages: picked))
    }

    func copySelection() {
        guard let selection,
              let text = V4MessageSelection.copyText(
                for: selection.selected(in: controller.displayedMessages),
                text: { messageActions.copyText($0) }
              ) else { return }
        MessageEntityOpener.copy(text)
        toastMessage = RedCodeL10n.string("chat_copied")
        exitSelection()
    }

    /// 多选删除（仅自己，019 批量接口）：先确认，私聊全部为自己的消息时可勾“同时为对方删除”。
    func deleteSelection() {
        guard let selection else { return }
        requestDelete(selection.selected(in: timelineSourceMessages))
    }

    // MARK: 会话内搜索

    var activeSearchHighlight: String? {
        guard let searchState, let searched = searchState.searchedQuery, !searchState.resultIDs.isEmpty else { return nil }
        return searched
    }

    var searchQueryBinding: Binding<String> {
        Binding(
            get: { searchState?.query ?? "" },
            set: { value in
                guard searchState != nil else { return }
                searchState?.query = value
                runSearch(debounce: true)
            }
        )
    }

    func enterSearch() {
        guard let makeMessageSearchController else { return }
        if searchController == nil {
            let made = makeMessageSearchController()
            made.rebuildIndex(chats: chatListController.chats)
            searchController = made
        }
        selection = nil
        withAnimation(V4Motion.eased(0.2)) { searchState = V4ChatSearchState() }
    }

    func exitSearch() {
        searchTask?.cancel()
        searchTask = nil
        withAnimation(V4Motion.eased(0.2)) { searchState = nil }
    }

    /// 输入时防抖 350ms；只搜本会话（本地索引 + 服务端，E2EE 下只有本地，规则同现有搜索）。
    func runSearch(debounce: Bool) {
        searchTask?.cancel()
        guard let query = searchState?.trimmedQuery, let searchController else { return }
        guard !query.isEmpty else {
            searchState?.clearResults()
            return
        }
        searchState?.isSearching = true
        let roomID = chat.roomID
        let token = authController.session?.token
        searchTask = Task {
            if debounce {
                try? await Task.sleep(nanoseconds: 350_000_000)
                guard !Task.isCancelled else { return }
            }
            await searchController.search(query: query, roomID: roomID, token: token)
            guard !Task.isCancelled, searchState?.trimmedQuery == query else { return }
            let ids = searchController.results.filter { $0.roomID == roomID }.map(\.id)
            searchState?.apply(results: ids, for: query)
            if let current = searchState?.currentID { jump(to: current) }
        }
    }

    func stepSearch(older: Bool) {
        let target = older ? searchState?.goOlder() : searchState?.goNewer()
        if let target { jump(to: target) }
    }

    // MARK: 媒体预览

    /// 预览里的“转发 / 在聊天中定位 / 删除”（删除走与长按菜单同一个确认面板）。
    var mediaPreviewActions: MediaPreviewActions {
        let locate: @MainActor (MediaPreviewItem) -> Void = { item in jump(to: item.messageID) }
        let delete: @MainActor (MediaPreviewItem) -> Void = { item in
            guard let message = controller.message(withID: item.messageID),
                  V4MessageSelection.canDelete(message, currentUserID: currentUserID) else {
                toastMessage = RedCodeL10n.string("chat_actions_unavailable")
                return
            }
            deleteOrDiscard(message)
        }
        // 审查发现 6：只有聊天页里找得到、且按长按菜单同一规则可删的消息才显示“删除”（发送中的本地消息不显示）。
        let canDelete: @MainActor (MediaPreviewItem) -> Bool = { item in
            guard let message = controller.message(withID: item.messageID) else { return false }
            return V4MessageSelection.canDelete(message, currentUserID: currentUserID)
        }
        guard chatServices != nil else { return MediaPreviewActions(onLocate: locate, onDelete: delete, canDelete: canDelete) }
        let forward: @MainActor (MediaPreviewItem) -> Void = { item in forwardFromPreview(item) }
        return MediaPreviewActions(onForward: forward, onLocate: locate, onDelete: delete, canDelete: canDelete)
    }

    func forwardFromPreview(_ item: MediaPreviewItem) {
        guard let message = controller.message(withID: item.messageID), messageActions.canForward(message) else {
            toastMessage = RedCodeL10n.string("chat_actions_unavailable")
            return
        }
        route = .forward(ChatForwardRoute(messages: [message]))
    }
}
