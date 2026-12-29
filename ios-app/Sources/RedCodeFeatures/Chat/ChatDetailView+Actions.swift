import SwiftUI
import AVKit
import PhotosUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

extension ChatDetailView {
    func enterRoom() async {
        guard let session = authController.session else {
            AppLog.warn("nav", "chat enter skipped: no session room=\(LogFormat.id(chat.roomID))")
            return
        }
        // 先挂接实时控制器，确保后台无感知同步期间或弱网/离线时仍能接收实时消息。
        await realtimeController.attachDetailController(controller, roomID: chat.roomID)
        do {
            try await controller.enterRoom(
                roomID: chat.roomID,
                token: session.token,
                currentUserID: session.user.id,
                peerUserID: chat.friendUserID
            )
            // 019：开通 `chat.peer_history_view` 时读取对方操作（清空、删除聊天、删好友），顶部显示提示。
            await controller.refreshPeerEvents(token: session.token, isPrivateChat: chat.roomType == .privateChat)
        } catch {
            // 控制器已记录 errorMessage；这里补一条日志，网络差时进不去聊天靠它看原因。
            AppLog.warn("nav", "chat enter failed room=\(LogFormat.id(chat.roomID))", error: error)
        }
    }

    // MARK: 视口已读（015 FR-021/022/024）

    /// 进入会话前配置视口已读：共享层不再自动上报（进入会话、收到新消息），改由视口驱动。
    func configureViewportRead() {
        controller.readReportGate = { _, _ in false }
        isReadWatermarkReady = false
        isReadSettleScheduled = false
        didJumpToFirstUnread = false
        let detail = controller
        let auth = authController
        readReporter.configure(
            currentUserID: currentUserID,
            initialWatermark: nil,
            messages: { detail.displayedMessages },
            report: { message in
                // 未登录不发请求，也不进 10s 退避循环（独立复核 #9）。
                guard let token = auth.session?.token else { throw ChatViewportReadSkipped() }
                try await detail.reportViewportRead(message, token: token)
            }
        )
        let realtime = realtimeController
        let roomID = chat.roomID
        let userID = currentUserID
        readReporter.onReported = { message in
            AppLog.info("read", "viewport reported room=\(LogFormat.id(roomID)) msg=\(LogFormat.id(message.id))")
            let remaining = detail.remainingUnread(after: message, currentUserID: userID)
            let mentions = detail.remainingUnreadMentions(after: message, currentUserID: userID)
            Task {
                await realtime.applyLocalReadReport(
                    roomID: roomID, readMessage: message, remaining: remaining, remainingMentions: mentions
                )
            }
        }
        // 倒排列表进会话时先排出最新的几行、再跳到未读分隔线：行的出现 / 消失回调不一定及时，
        // 上报前按系统列表此刻真正在视口里的行校正，没看到的未读不会被报成已读。
        let pin = listPin
        readReporter.visibleRowsProvider = { pin.visibleRowIDs() }
        readReporter.setAppActive(scenePhase == .active)
    }

    /// enterRoom 完成：按服务端已读位置（`last_read_at` / `last_read_message_id` / 未读数）设初始水位，页面算可见。
    /// `session` 是 configure 之后记下的上报器代次：`.task` 已取消或已离开会话时不再执行（独立复核 #10）。
    func readWatermarkReady(session: Int) {
        guard !Task.isCancelled else { return }
        let live = liveChat
        let mergedRead = ChatSummary.latestReadPosition(
            (chat.lastReadMessageID, chat.lastReadAt),
            (live.lastReadMessageID, live.lastReadAt)
        )
        let watermark = ChatViewportReadState.initialWatermark(
            messages: controller.timelineMessages,
            lastReadMessageID: mergedRead.id,
            lastReadAt: mergedRead.at,
            unreadCount: live.unreadCount
        )
        guard readReporter.watermarkReady(watermark, session: session) else { return }
        isReadWatermarkReady = true
        syncReadPageVisibility()
        settleReadPositionIfReady()
        clearMarkedUnreadIfNeeded()
    }

    /// 会话页对视口已读而言是否可见：Tab 选中、enterRoom 完成、没有 sheet / fullScreenCover 盖住（独立复核 #3）。
    var isReadPageVisible: Bool {
        ChatViewportReadState.isPageVisible(
            tabSelected: isTabSelected,
            watermarkReady: isReadWatermarkReady,
            coveredByModal: isPinnedListPresented || isStickerStorePresented || isPhotoPickerPresented
                || isCameraPresented || isCameraGuidePresented || isFileImporterPresented || translatePickerMessageID != nil
        )
    }

    func syncReadPageVisibility() {
        readReporter.setPageVisible(isReadPageVisible)
    }

    /// 打开「标为未读」但没有未读消息的会话：视口已读不会上报，单独取消标记（独立复核 #1）。
    /// 页面被盖住 / 在后台时不清（与视口已读同一条件），等可见后再清。
    func clearMarkedUnreadIfNeeded() {
        guard isReadPageVisible, scenePhase == .active, liveChat.markedUnread, liveChat.unreadCount <= 0,
              let token = authController.session?.token else { return }
        let list = chatListController
        let roomID = chat.roomID
        Task { _ = try? await list.clearMarkedUnreadOnOpen(roomID: roomID, token: token) }
    }

    /// 首屏定位（未读分隔线，含补滚 / 异步未读 @ 跳转）结束后才开始按视口上报：之前排出过的最新几行、滚动途中扫过的行不算看到。
    func settleReadPositionIfReady() {
        guard isReadWatermarkReady, didResolveUnreadAnchor, !isLandingPending, !isReadSettleScheduled else { return }
        isReadSettleScheduled = true
        let reporter = readReporter
        let session = reporter.session
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) {
            guard reporter.session == session else { return }
            reporter.setPositionSettled(true)
        }
    }

    func loadBackgroundPreference() async {
        guard let chatPreferencesStore else {
            return
        }
        if let preference = try? await chatPreferencesStore.loadBackground() {
            backgroundPreference = preference
        }
    }

    /// 进入会话后加载菜单需要的状态：收藏集合与翻译可用性（失败时静默，入口保持隐藏）。
    func loadMenuState() async {
        guard let token = authController.session?.token else { return }
        await messageActions.loadFavorites(roomID: chat.roomID, token: token)
        await translation.refreshAvailability(token: token)
        await refreshPinPolicy()
    }

    /// 当前账号能否置顶/取消置顶消息：群聊看群主/管理员/群设置开关，私聊与收藏夹恒可。
    var canPinMessages: Bool {
        GroupPolicy.canPinMessages(roomType: chat.roomType, policy: groupPolicy)
    }

    /// 能否发起投票：群主/管理员恒可，普通成员需群设置 member_can_create_polls；角色/策略未知时隐藏入口。
    var canCreatePolls: Bool {
        GroupPolicy.canCreatePolls(roomType: chat.roomType, policy: groupPolicy)
    }

    /// 输入框是否提供「@所有人」建议：仅群主/管理员。
    var canMentionAll: Bool {
        GroupPolicy.canMentionAll(roomType: chat.roomType, policy: groupPolicy)
    }

    /// 群聊：拉取群资料 + 成员 + 设置以得出置顶权限；失败保留上次判定（服务端 403 仍会兜底）。
    /// 多处会并发调用：请求返回后若任务已取消、或已有更新的一次重读开始，则不写回（审查 L3）。
    func refreshPinPolicy(isCurrent: @MainActor () -> Bool = { true }) async {
        guard chat.roomType == .group,
              let makeGroupManagementController,
              let session = authController.session else { return }
        groupPolicyLoadGeneration &+= 1
        let generation = groupPolicyLoadGeneration
        let group = makeGroupManagementController()
        do {
            try await group.loadGroupBundle(roomID: chat.roomID, token: session.token, currentUserID: session.user.id)
            guard !Task.isCancelled, isCurrent(), generation == groupPolicyLoadGeneration else { return }
            groupPolicy = group.policy(currentUserID: session.user.id)
            groupMembers = group.members
        } catch {
            // 保留已有判定。
        }
    }

    /// 打开中的群会话收到群事件（群主转让、角色变化、群设置 / 资料 / 公告变更）：合并 0.4 秒内的多条后重读
    /// 群资料 + 成员 + 设置，置顶 / 投票 / @所有人入口、头部成员数与发送者角色标签随之更新（011 T045）。
    /// 合并窗口内任一事件涉及群主变化时一并重读“清空聊天记录”（仅群主）权限（审查 M1）。
    func scheduleGroupPolicyRefresh(ownership: Bool) {
        groupRefresh.schedule(ownership: ownership) { ownership, isCurrent in
            AppLog.info("chat", "group policy refresh after realtime event room=\(LogFormat.id(chat.roomID)) ownership=\(ownership)")
            await refreshPinPolicy(isCurrent: isCurrent)
            if ownership, isCurrent() { await conversation.refreshPermission() }
        }
    }

    // MARK: 群内直接联系

    /// 群聊里点发送者头像/名称能否弹资料卡（群主/管理员点任何其他成员；普通成员仅在开关开启时点群主/管理员）。
    func directContactMember(senderID: String) -> RoomMember? {
        guard chat.roomType == .group, directContactActions != nil, let groupPolicy else { return nil }
        return groupPolicy.directContactMember(userID: senderID, members: groupMembers)
    }

    func openContactCard(senderID: String) {
        guard let member = directContactMember(senderID: senderID), let actions = directContactActions else { return }
        contactTarget = actions.target(for: member)
    }

    /// 群聊里点发送者：可直接联系 → 资料卡；后台开启「群成员资料仅群主/管理员可见」且对方是同群普通成员 → 轻提示；
    /// 其余保持原样（nil，头像/名称不可点）。
    func senderTapHandler(senderID: String, isSelf: Bool) -> (() -> Void)? {
        guard !isSelf, chat.roomType == .group, directContactActions != nil, let groupPolicy else { return nil }
        switch groupPolicy.memberTapAction(
            userID: senderID,
            members: groupMembers,
            profileAdminOnly: contactsController.groupMemberProfileAdminOnly,
            friendIDs: contactsController.friendUserIDs
        ) {
        case .contact:
            return { openContactCard(senderID: senderID) }
        case .restricted:
            return { toastMessage = RedCodeUserText.memberProfileRestrictedMessage }
        case .none:
            return nil
        }
    }

    /// 024 FR-009：点气泡里的 `@名字`（已对应到群成员）：沿用点发送者头像的同一套入口与受限规则——
    /// 可直接联系 → 资料卡；开关开启且受限 → 轻提示；其余（自己、不可联系）无动作。
    func openMentionedMember(userID: String) {
        guard userID != currentUserID else { return }
        senderTapHandler(senderID: userID, isSelf: false)?()
    }

    /// 群聊发送者显示名：好友备注 > 昵称 > 账号（V23-30）；开关开启时受限成员不回落 `sender_username`
    /// （见 `GroupPolicy.senderDisplayName`）；私聊/收藏原样。
    func senderDisplayName(senderID: String, rawName: String) -> String {
        guard chat.roomType == .group else { return rawName }
        return GroupPolicy.senderDisplayName(
            policy: groupPolicy,
            senderID: senderID,
            rawName: rawName,
            currentUserID: currentUserID,
            members: groupMembers,
            profileAdminOnly: contactsController.groupMemberProfileAdminOnly,
            friendIDs: contactsController.friendUserIDs,
            remarks: contactsController.friendRemarks
        )
    }

    /// 打开私聊 + 推入新的聊天详情所需的能力；私聊/收藏夹或缺少详情控制器工厂时为 nil。
    var directContactActions: GroupDirectContactActions? {
        guard chat.roomType == .group, let makeDetailController else { return nil }
        let contactsController = contactsController
        let chatListController = chatListController
        let realtimeController = realtimeController
        let authController = authController
        return GroupDirectContactActions(
            displayName: { member in
                GroupPolicy.contactCardName(
                    member: member,
                    contact: contactsController.contacts.first { $0.userID == member.userID }
                )
            },
            openChat: { member in
                guard let token = authController.session?.token else { throw CancellationError() }
                let contact = ContactSummary(
                    userID: member.userID, username: member.username, nickname: member.nickname,
                    avatarURL: member.avatarURL, avatarObjectKey: member.avatarObjectKey, friendshipStatus: "none"
                )
                let chat = try await contactsController.ensurePrivateChat(contact: contact, token: token)
                try? chatListController.upsertChatSummary(chat)
                await realtimeController.syncRooms(chatListController.chats.map(\.roomID), pruneMissing: false)
                return chat
            },
            destination: { chat in
                AnyView(directChatDestination(chat, makeDetailController: makeDetailController))
            },
            avatarResolver: avatarContext.loader.map(GroupAvatarResolver.init(loader:)),
            token: { authController.session?.token },
            profileAdminOnly: { contactsController.groupMemberProfileAdminOnly },
            friendIDs: { contactsController.friendUserIDs }
        )
    }

    private func directChatDestination(
        _ chat: ChatSummary,
        makeDetailController: @escaping @MainActor () -> ChatDetailController
    ) -> ChatDetailView {
        ChatDetailView(
            authController: authController,
            chat: chat,
            realtimeController: realtimeController,
            controller: makeDetailController(),
            chatListController: chatListController,
            makeGroupManagementController: makeGroupManagementController,
            contactsController: contactsController,
            mediaAPI: mediaAPI,
            emojiAPI: emojiAPI,
            attachmentCache: attachmentCache,
            chatPreferencesStore: chatPreferencesStore,
            makeMessageSearchController: makeMessageSearchController,
            makeEmojiStickerController: makeEmojiStickerController,
            avatarCache: avatarCache,
            chatServices: chatServices,
            makeDetailController: makeDetailController
        )
    }

    /// 从搜索 / 收藏跳转进来时定位并高亮目标消息；目标不在最近 50 条里就保持在底部。
    func focusIfNeeded() {
        guard let focusMessageID, controller.messages.contains(where: { $0.id == focusMessageID }) else { return }
        highlightedMessageID = focusMessageID
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.4) {
            if highlightedMessageID == focusMessageID { highlightedMessageID = nil }
        }
    }

    /// 点置顶条：跳到当前显示的那条，并轮换到更早的一条（原型 `pin-jump`）。
    func openPinnedBar() {
        guard let target = pinCarousel.advance(in: controller.pinnedMessages) else { return }
        jump(to: target.id)
    }

    /// 置顶条右侧按钮：打开置顶列表（顺便刷新置顶权限，决定是否显示“取消置顶”）。
    func openPinnedList() {
        guard !controller.pinnedMessages.isEmpty else { return }
        isPinnedListPresented = true
        Task { await refreshPinPolicy() }
    }

    /// 置顶列表点选：先收起面板，再跳转（面板收起动画期间滚动会被系统吞掉）。
    func selectPinned(_ message: ChatMessage) {
        isPinnedListPresented = false
        afterSheetDismiss { jump(to: message.id) }
    }

    /// 全部取消置顶：逐条调用现有接口（服务端无批量接口）。
    func unpinAll() {
        let targets = controller.pinnedMessages
        guard !targets.isEmpty else { return }
        isPinnedListPresented = false
        for message in targets { pin(message, pinned: false) }
        toastMessage = RedCodeL10n.string("v4_chat_unpinned_all")
    }

    func jump(to messageID: String) {
        guard let token = authController.session?.token else { return }
        Task { await controller.jumpToMessage(messageID: messageID, token: token) }
    }

    func loadStickerPacksIfNeeded() {
        guard let token = authController.session?.token,
              let makeEmojiStickerController else {
            return
        }
        let resolvedController: EmojiStickerController
        if let stickerController {
            resolvedController = stickerController
        } else {
            let newController = makeEmojiStickerController()
            stickerController = newController
            resolvedController = newController
        }
        Task {
            await resolvedController.load(token: token)
        }
    }

    func send() {
        guard let session = authController.session else {
            return
        }
        // 编辑态下回车/发送键保存编辑，而不是发出新消息。
        if messageActions.editingMessage != nil {
            saveEdit()
            return
        }
        let text = draftText
        let files = pendingFiles
        realtimeController.typingOutput.stop(roomID: chat.roomID)
        if !files.isEmpty {
            // 带附件：先按服务端上传策略本地预检，超限时保留草稿与附件，只提示含上限的文案。
            // 预检（与说明文字的发送前翻译）期间禁用发送（发送键与外接键盘回车），避免连按重复发送同一组附件。
            isPreflightingSend = true
            Task {
                let violation = await controller.preflightViolation(files: files, token: session.token)
                if let violation {
                    isPreflightingSend = false
                    controller.setErrorMessage(RedCodeUserText.message(for: violation))
                    return
                }
                // 说明文字发送前翻译：失败不发原文（草稿与附件保留）；文件名与附件本身不翻译。
                var caption = text
                var captionOriginal: String?
                if shouldTranslateOnSend(text) {
                    guard let payload = await translatedPayload(for: text, session: session) else {
                        isPreflightingSend = false
                        return
                    }
                    caption = payload.content
                    captionOriginal = payload.originalText
                }
                isPreflightingSend = false
                draftText = ""
                translationStash = nil
                // 只移除本次发出的附件：预检期间新拖入 / 粘贴的附件留在待发区。
                pendingFiles.removeAll { pending in files.contains { $0.localURL == pending.localURL } }
                sendOriginalImages = false
                imageVariants = ImageSendVariants()
                showEmojiPalette = false
                showMorePanel = false
                do {
                    _ = try await controller.sendPreparedMedia(
                        files: files,
                        caption: caption,
                        token: session.token,
                        currentUserID: session.user.id,
                        currentUserName: session.user.displayName,
                        captionOriginalText: captionOriginal
                    )
                } catch {
                    // pending message 会保留为 failed，用户可通过上下文重试。
                }
            }
            return
        }
        // 发送前翻译（msg.send_translation）：先翻译再发；译文回来前输入框保持原样，失败不发原文。
        if shouldTranslateOnSend(text) {
            guard !sendTranslation.isBusy else { return }
            sendTranslated(text: text, session: session)
            return
        }
        // 链接预览（011 FR-022）：预览条仍显示且正文还含该网址时带 token，发送后清空草稿预览。
        let linkPreviewToken = linkPreviewDraft.tokenForSending(text: text)
        linkPreviewDraft.reset()
        draftText = ""
        showEmojiPalette = false
        showMorePanel = false
        pendingFiles = []
        Task {
            do {
                if files.isEmpty {
                    _ = try await controller.sendText(
                        text,
                        token: session.token,
                        currentUserID: session.user.id,
                        currentUserName: session.user.displayName,
                        linkPreviewToken: linkPreviewToken
                    )
                } else {
                    _ = try await controller.sendPreparedMedia(
                        files: files,
                        caption: text,
                        token: session.token,
                        currentUserID: session.user.id,
                        currentUserName: session.user.displayName
                    )
                }
            } catch {
                // pending message 会保留为 failed，用户可通过上下文重试（后续 UI 继续细化）。
            }
        }
    }

    func delete(_ message: ChatMessage) {
        guard let token = authController.session?.token else {
            return
        }
        Task {
            try? await controller.deleteMessage(messageID: message.id, token: token)
        }
    }

    /// 群主/管理员撤回他人消息：乐观显示“已被管理员撤回”，失败回滚；403 提示本地化文案并刷新权限。
    func recall(_ message: ChatMessage) {
        guard let token = authController.session?.token else {
            return
        }
        Task {
            do {
                try await controller.deleteMessage(messageID: message.id, recalledByAdmin: true, token: token)
            } catch {
                toastMessage = controller.errorMessage ?? RedCodeUserText.message(for: error)
                if let failure = error as? NetworkFailure, failure.kind == .forbidden {
                    await refreshPinPolicy()
                }
            }
        }
    }

    func pin(_ message: ChatMessage, pinned: Bool) {
        guard let token = authController.session?.token else {
            return
        }
        Task {
            do {
                try await controller.setMessagePinned(messageID: message.id, pinned: pinned, token: token)
            } catch {
                if let failure = error as? NetworkFailure, failure.kind == .forbidden {
                    toastMessage = controller.errorMessage
                    await refreshPinPolicy()
                }
            }
        }
    }

    func resend(_ message: ChatMessage) {
        guard let token = authController.session?.token else {
            return
        }
        Task {
            try? await controller.resendMessage(messageID: message.id, token: token)
        }
    }

    func toggleReaction(_ message: ChatMessage, reactionKey: String) {
        // 保留原文（已撤回 / 对方已删除或清空聊天记录）不能表态（019 FR-012）。
        guard !message.isRetainedReveal, !message.isDeleted, let token = authController.session?.token else {
            return
        }
        Task {
            try? await controller.toggleReaction(messageID: message.id, reactionKey: reactionKey, token: token)
        }
    }

    // MARK: 批次 B 新增动作

    func copy(_ message: ChatMessage) {
        guard let text = messageActions.copyText(message) else { return }
        #if canImport(UIKit)
        UIPasteboard.general.string = text
        #elseif canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
        #endif
        toastMessage = RedCodeL10n.string("chat_copied")
    }

    func toggleFavorite(_ message: ChatMessage) {
        guard let token = authController.session?.token else { return }
        Task {
            await messageActions.toggleFavorite(message, token: token)
            if let error = messageActions.errorMessage { toastMessage = error }
        }
    }

    func saveEdit() {
        guard let token = authController.session?.token else { return }
        let translate = translateForEdit()
        Task {
            await messageActions.saveEdit(token: token, translate: translate)
        }
    }

    func requestTranslation(_ message: ChatMessage, source: TranslationLanguage, target: TranslationLanguage) {
        guard let session = authController.session else { return }
        let context = TranslationContextBuilder.build(
            messages: controller.displayedMessages,
            target: message,
            selfUserID: session.user.id
        )
        Task {
            await translation.request(
                message: message,
                source: source,
                target: target,
                token: session.token,
                context: context
            )
        }
    }
}
