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
    /// 时间线：日期分隔、未读分隔线、消息及其合并排版（纯逻辑见 `V4ChatTimeline`）。
    var timelineItems: [V4TimelineItem] {
        let today = Date()
        let locale = RedCodeL10n.effectiveLanguage.locale
        return V4ChatTimeline.build(
            messages: timelineSourceMessages,
            currentUserID: currentUserID,
            isGroup: chat.roomType == .group,
            unreadAnchorID: unreadAnchorID,
            pollsAvailable: controller.polls != nil
        ) { day in
            ChatPresentation.dayLabel(
                for: day,
                today: today,
                locale: locale,
                todayLabel: RedCodeL10n.string("chat_today"),
                yesterdayLabel: RedCodeL10n.string("chat_yesterday"),
                dayBeforeYesterdayLabel: RedCodeL10n.string("chat_day_before_yesterday")
            )
        }
    }

    var messageList: some View {
        let items = timelineItems
        return Group {
            if controller.displayedMessages.isEmpty && !controller.isLoading {
                emptyCard
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
            } else {
                ScrollViewReader { proxy in
                    // 倒排列表：整个列表上下翻转、每行再翻回来，数据从新到旧排。列表的起点（偏移 0）就是最新一条，
                    // 进会话不用滚动就在底部；行高估算值的修正、加载更早历史都发生在视口之外，不会带动画面；
                    // 键盘弹出、最后一条变高时内容贴着底边，不需要补滚。内容不满一屏时贴底显示（设计稿 `.messages { margin-top: auto }`）。
                    List {
                        bottomSentinel
                        ForEach(items.reversed()) { item in
                            switch item {
                            case .day(_, let label):
                                noticeRow { V4ChatPill(text: label).accessibilityAddTraits(.isHeader) }
                            case .unreadSeparator:
                                V4UnreadSeparator()
                                    .v4FlippedVertically()
                                    .listRowInsets(EdgeInsets())
                                    .listRowSeparator(.hidden)
                                    .listRowBackground(Color.clear)
                            case .message(let message, let layout):
                                messageRow(message, layout: layout)
                            }
                        }
                        topSentinel(proxy)
                    }
                    .listStyle(.plain)
                    .opacity(isPrePositioning ? 0 : 1)
                    .environment(\.defaultMinListRowHeight, 1)
                    .redcodeScrollContentBackgroundHidden()
                    .v4DismissesKeyboardOnScroll()
                    .v4PinsInvertedList(
                        listPin,
                        onBackgroundTap: { dismissInputPanels() },
                        onRowLongPress: (selection == nil && actionSheetMessageID == nil) ? { rowID in
                            guard let message = timelineSourceMessages.first(where: { $0.id == rowID }) else {
                                return false
                            }
                            openActions(for: message)
                            return true
                        } : nil
                    )
                    .v4FlippedVertically()
                    .onChange(of: items.map(\.id)) { ids in
                        // 离开底部看历史时行变了（来新消息、上面的消息被撤回）：把屏幕上的内容放回原位。
                        listPin.rowsChanged(to: ids.reversed())
                    }
                    .overlay(alignment: .bottomTrailing) {
                        // 024 FR-008：有未读 @ 时在“回到底部”按钮上方出现“@”按钮；回到底部按钮不在时贴底。
                        // 把动画收进 overlay 内部，避免挂在整个倒排 List 上驱动整表布局动画。
                        ZStack {
                            if showsMentionButton {
                                mentionButton()
                                    .padding(.bottom, showsBackToLatestButton ? Self.mentionButtonLift : 0)
                                    .transition(.scale(scale: 0.6).combined(with: .opacity))
                            }
                        }
                        .animation(V4Motion.eased(0.18), value: showsMentionButton)
                        .animation(V4Motion.eased(0.18), value: showsBackToLatestButton)
                    }
                    .overlay(alignment: .bottomTrailing) {
                        // 跳转上下文时常驻；普通上翻离开底部时出现，带新消息计数（011 T046）。
                        ZStack {
                            if showsBackToLatestButton {
                                backToLatestButton(proxy)
                                    .transition(.scale(scale: 0.6).combined(with: .opacity))
                            }
                        }
                        .animation(V4Motion.eased(0.18), value: showsBackToLatestButton)
                    }
                    .onChange(of: controller.displayedMessages.map(\.id)) { _ in
                        let anchoredNow = resolveUnreadAnchorIfNeeded(proxy)
                        if !anchoredNow { prePositionBeforeAnchor(proxy) }
                        markMessagesPainted()
                        readReporter.messagesChanged()
                        // 查看跳转上下文时不追随新消息滚到底部，避免把用户拉离目标消息。
                        guard !controller.isViewingContext else { return }
                        // 离开底部时别人的新消息只计数，不打断阅读；在底部或本人发出时滚到最新（015 FR-022）。
                        let wasAtBottom = scrollToLatest.isAtBottom
                        let follow = scrollToLatest.messagesChanged(controller.displayedMessages, currentUserID: currentUserID)
                        // 首屏刚定位到未读分隔线：不再先滚到底部（会把末尾的未读消息扫进视口）；
                        // 有未读时缓存阶段（首屏定位前）也不先滚到底（独立复核 #2）。
                        // 倒排列表：在底部时新消息直接出现在底边，不用滚；离开底部（本人发出）才滚回最新。
                        if follow, !anchoredNow, mayScrollToLatestBeforeAnchor, !wasAtBottom,
                           focusMessageID == nil || highlightedMessageID == nil {
                            scrollToBottom(proxy)
                        }
                    }
                    .onChange(of: controller.isLoading) { _ in
                        resolveUnreadAnchorIfNeeded(proxy)
                    }
                    .onChange(of: controller.isSyncing) { _ in
                        resolveUnreadAnchorIfNeeded(proxy)
                    }
                    .onChange(of: isReadWatermarkReady) { _ in
                        resolveUnreadAnchorIfNeeded(proxy)
                    }
                    .onChange(of: controller.jumpRequest) { request in
                        guard let request else { return }
                        handleJump(request, proxy: proxy)
                    }
                    .onChange(of: highlightedMessageID) { id in
                        // 由 `handleJump` 发起的跳转已在 `handleJump` 中调度一次滚动，避免两次并发 animated scrollTo 互抢。
                        guard let id, controller.jumpRequest?.messageID != id else { return }
                        DispatchQueue.main.async {
                            withAnimation(.easeOut(duration: 0.2)) {
                                proxy.scrollTo(id, anchor: .center)
                            }
                        }
                    }
                    .onAppear {
                        listPin.rowsChanged(to: timelineItems.map(\.id).reversed())
                        if let request = controller.jumpRequest {
                            handleJump(request, proxy: proxy)
                        }
                        // 从用户详情等子页返回：列表原位还在，不再重新定位 / 滚到底。
                        guard !hasEnteredRoom else { return }
                        scrollToLatest.timelineAppeared(controller.displayedMessages, currentUserID: currentUserID)
                        // 倒排列表一出现就在最新一条，这里不需要滚到底部；只记下首屏窗口，窗口内的补滚不带动画。
                        initialScrollDeadline = Date().addingTimeInterval(0.9)
                        if !resolveUnreadAnchorIfNeeded(proxy) { prePositionBeforeAnchor(proxy) }
                        holdListUntilLandingIfNeeded()
                        markMessagesPainted()
                    }
                }
            }
        }
        .frame(maxHeight: .infinity)
    }

    /// 空会话卡片（原型 `.chat-empty .ce-card`）：点问候大表情直接发一条 👋（收藏夹 / 不能发消息时只显示表情）。
    private var emptyCard: some View {
        VStack(spacing: 6) {
            Button(action: sendGreeting) {
                V4ReactionGlyph(key: "👋", size: 84)
                    .frame(width: 96, height: 96)
                    .contentShape(Rectangle())
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.88))
            .disabled(!canSendGreeting)
            .accessibilityLabel(Text(verbatim: RedCodeL10n.string("v4_chat_empty_greet")))
            .accessibilityIdentifier("chat-empty-greet")
            .padding(.bottom, 2)
            Text(verbatim: RedCodeL10n.string("chat_empty_title"))
                .font(theme.font(.lg, weight: .semibold))
                .foregroundColor(theme.colors.text)
            Text(verbatim: RedCodeL10n.string(chat.roomType == .favorite ? "v4_chat_empty_saved_hint" : "v4_chat_empty_greet_hint"))
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.textSecondary)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
        }
        .padding(.vertical, 22)
        .padding(.horizontal, 24)
        .frame(maxWidth: 260)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 22, style: .continuous), style: .panel))
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("chat-empty-card")
    }

    private var canSendGreeting: Bool {
        V4EmptyChatGreeting.canSend(
            roomType: chat.roomType,
            isSignedIn: authController.session != nil,
            peerAccountDeleted: isPeerAccountDeleted,
            alreadySent: isGreetingSent
        )
    }

    /// 问候：不动输入框里的草稿，直接发一条 👋。发出后到首条消息出现前禁用，快速连点只发一条（审查发现 9）。
    private func sendGreeting() {
        guard let session = authController.session, canSendGreeting else { return }
        isGreetingSent = true
        Task {
            do {
                _ = try await controller.sendText(
                    "👋",
                    token: session.token,
                    currentUserID: session.user.id,
                    currentUserName: session.user.displayName
                )
            } catch {
                isGreetingSent = false
            }
        }
    }

    /// 首屏定位前列表能否直接停在最新一条（独立复核 #2）：会话已知有未读时不行，要等未读落点
    /// （期间按住列表不显示，也不追随新消息滚到底部）。
    var mayScrollToLatestBeforeAnchor: Bool {
        ChatViewportReadState.mayScrollToLatestBeforeAnchor(
            anchorResolved: didResolveUnreadAnchor, knownUnread: max(chat.unreadCount, liveChat.unreadCount)
        )
    }

    /// 列表是上下翻转的（倒排）：传给 `ScrollViewProxy.scrollTo` 的对齐点要反过来，屏幕上的“顶部”对应列表自己的底部。
    static let visualTop = UnitPoint.bottom
    static let visualBottom = UnitPoint.top

    /// 未读分隔线 / 第一条未读放在视口上部（015 FR-020）。
    /// SwiftUI List（UICollectionView）只认顶部 / 居中 / 底部三种对齐，自定义比例会落成居中（模拟器实测），所以用顶部。
    static let unreadAnchorPoint = visualTop

    /// 首屏消息加载完后确定未读分隔线的位置（只算一次，015 FR-020：锚点按服务端水位），并把列表滚到分隔线。
    /// 返回本次是否定位到了分隔线。
    @discardableResult
    private func resolveUnreadAnchorIfNeeded(_ proxy: ScrollViewProxy) -> Bool {
        guard ChatViewportReadState.canResolveUnreadAnchor(
            alreadyResolved: didResolveUnreadAnchor,
            roomID: controller.roomID,
            isLoading: controller.isLoading,
            isSyncing: controller.isSyncing,
            hasMessages: !controller.displayedMessages.isEmpty,
            isViewingContext: controller.isViewingContext
        ) else { return false }
        let scrolledBeforeAnchor = mayScrollToLatestBeforeAnchor
        didResolveUnreadAnchor = true
        guard focusMessageID == nil else {
            isLandingPending = false
            settleReadPositionIfReady()
            return false
        }
        let mergedRead = ChatSummary.latestReadPosition(
            (chat.lastReadMessageID, chat.lastReadAt),
            (liveChat.lastReadMessageID, liveChat.lastReadAt)
        )
        let unreadCount = liveChat.unreadCount
        unreadAnchorID = V4ChatTimeline.unreadAnchorID(
            messages: controller.displayedMessages,
            lastReadMessageID: mergedRead.id,
            lastReadAt: mergedRead.at,
            unreadCount: unreadCount,
            currentUserID: currentUserID
        )
        // 用户在缓存阶段已经手动拖动浏览：只更新锚点并启动落定门禁，不再强行滚走打断阅读。
        if listPin.hasUserScrolled {
            isLandingPending = false
            isPrePositioning = false
            hasPaintedMessages = true
            settleReadPositionIfReady()
            return false
        }
        // 024 FR-007：有最早一条未读 @ 时先落到它；目标不可用（已删 / 被隐藏 / 加载失败）静默回落到下面的第一条未读。
        if let mentionTarget = ChatMentionLanding.initialTarget(
            firstUnreadMentionMessageID: liveChat.firstUnreadMentionMessageID,
            roomType: chat.roomType,
            focusMessageID: focusMessageID,
            unreadCount: unreadCount,
            unreadMentionCount: liveChat.unreadMentionCount
        ), let token = authController.session?.token {
            isLandingPending = true
            // 目标已在已加载消息里：先无动画滚到位，下面的跳转只负责高亮（它的滚动带动画，从最新一条滚过来会被看到）。
            if controller.displayedMessages.contains(where: { $0.id == mentionTarget && !$0.isDeleted }) {
                applyInitialLanding(mentionID: mentionTarget, proxy)
            }
            let targetRoomID = chat.roomID
            Task { @MainActor in
                let outcome = await ChatMentionLanding.jumpWithRetry {
                    await controller.jumpToMessage(messageID: mentionTarget, token: token, reportsUnavailable: false)
                }
                guard !Task.isCancelled, controller.roomID == targetRoomID else { return }
                lastMentionJumpID = mentionTarget
                if ChatMentionLanding.shouldFallbackToUnread(after: outcome) {
                    lastMentionJumpID = nil
                    if unreadAnchorID != nil { applyInitialLanding(mentionID: nil, proxy) }
                    scrollToUnreadAnchor(proxy, scrolledBeforeAnchor: scrolledBeforeAnchor)
                }
                // 目标不在已加载消息里（要另拉上下文）：跳转自带的滚动结束后再露出列表并启动已读落定计时。
                releaseListHold(after: 0.35)
                isLandingPending = false
                settleReadPositionIfReady()
            }
            // 落点由异步跳转决定：先不滚到底部，也不让后续“新消息追随”把视口拉走。
            return true
        }
        if unreadAnchorID != nil {
            applyInitialLanding(mentionID: nil, proxy)
        } else {
            // 没有分隔线可落（水位不在已加载范围等）：下面补滚到底部，滚完露出。
            releaseListHold(after: 0.35)
        }
        let landed = scrollToUnreadAnchor(proxy, scrolledBeforeAnchor: scrolledBeforeAnchor)
        isLandingPending = false
        settleReadPositionIfReady()
        return landed
    }

    /// 最终定位（`resolveUnreadAnchorIfNeeded`）要等控制器把消息追平；这之前先把视口放到预计落点
    /// （`V4ChatTimeline.provisionalLanding`）：已加载到的未读 @ 居中，否则预计的未读分隔线置顶。
    /// 只滚动并预先画出分隔线，不算“已定位”——已读上报、加载更早历史等仍等最终定位；最终定位会重新计算并覆盖。
    private func prePositionBeforeAnchor(_ proxy: ScrollViewProxy) {
        guard !didResolveUnreadAnchor, !listPin.hasUserScrolled, focusMessageID == nil, !controller.isViewingContext else { return }
        let mergedRead = ChatSummary.latestReadPosition(
            (chat.lastReadMessageID, chat.lastReadAt),
            (liveChat.lastReadMessageID, liveChat.lastReadAt)
        )
        let unreadCount = liveChat.unreadCount
        let mentionTarget = ChatMentionLanding.initialTarget(
            firstUnreadMentionMessageID: liveChat.firstUnreadMentionMessageID,
            roomType: chat.roomType,
            focusMessageID: focusMessageID,
            unreadCount: unreadCount,
            unreadMentionCount: liveChat.unreadMentionCount
        )
        guard let landing = V4ChatTimeline.provisionalLanding(
            messages: controller.displayedMessages,
            mentionTargetID: mentionTarget,
            lastReadMessageID: mergedRead.id,
            lastReadAt: mergedRead.at,
            unreadCount: unreadCount,
            currentUserID: currentUserID
        ) else { return }
        if unreadAnchorID != landing.unreadAnchorID { unreadAnchorID = landing.unreadAnchorID }
        applyInitialLanding(mentionID: landing.mentionID, proxy)
    }

    /// 首次落点：无动画滚到未读 @（居中）或未读分隔线（置顶）。
    /// 列表还没带着消息露出过时先不显示，滚到位后（固定约 0.2s，不依赖网络）再露出，看不到从最新一条跳过来的过程。
    private func applyInitialLanding(mentionID: String?, _ proxy: ScrollViewProxy) {
        if !hasPaintedMessages {
            isPrePositioning = true
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.2) {
                isPrePositioning = false
                hasPaintedMessages = true
            }
        }
        let scroll = {
            if let mentionID {
                proxy.scrollTo(mentionID, anchor: .center)
            } else {
                proxy.scrollTo(V4TimelineItem.unreadSeparatorID, anchor: Self.unreadAnchorPoint)
            }
        }
        // 分隔线行要等下一轮渲染才存在；行高是估算值，稍后再定位一次。
        DispatchQueue.main.async(execute: scroll)
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.15, execute: scroll)
    }

    /// 等落点的最长时间：超过就先把本机缓存露出来（网络慢 / 离线时不让页面一直空着）。
    static let landingHoldTimeout: TimeInterval = 1.2

    /// SWR：有本机缓存时立即露出消息（不再隐藏 1.2s 等网络转圈）；
    /// 已读上报仍由 `readWatermarkReady` 与 `didResolveUnreadAnchor` 门禁保护，服务端返回后无感校正未读分隔线。
    private func holdListUntilLandingIfNeeded() {
        guard !hasPaintedMessages, !controller.displayedMessages.isEmpty else { return }
        markMessagesPainted()
    }

    /// 结束“按住不显示”（没有首次落点可用、或落点由别的滚动负责时调用）。已经露出过则无操作。
    private func releaseListHold(after delay: TimeInterval) {
        guard !hasPaintedMessages else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + delay) {
            guard !hasPaintedMessages else { return }
            isPrePositioning = false
            hasPaintedMessages = true
        }
    }

    /// 记下“列表已带着消息露出过”（下一轮主循环才置位：本轮里的首次落点仍算第一次出现；按住不显示期间不算）。
    private func markMessagesPainted() {
        guard !hasPaintedMessages, !controller.displayedMessages.isEmpty else { return }
        DispatchQueue.main.async {
            if !isPrePositioning { hasPaintedMessages = true }
        }
    }

    /// 未读分隔线落点（015 FR-020）：滚到分隔线；没有分隔线时补滚到底部。返回是否定位到了分隔线。
    @discardableResult
    private func scrollToUnreadAnchor(_ proxy: ScrollViewProxy, scrolledBeforeAnchor: Bool) -> Bool {
        guard unreadAnchorID != nil else {
            // 定位前因有未读没先滚到底、最后却没有分隔线（水位不在已加载范围等）：现在补滚到底。
            if !scrolledBeforeAnchor { scrollToBottom(proxy, settleAfter: 0.3) }
            return false
        }
        // 行高是估算值，第一次可能停在半途，稍后再定位两次。
        for delay in [0.15, 0.45] {
            DispatchQueue.main.asyncAfter(deadline: .now() + delay) {
                proxy.scrollTo(V4TimelineItem.unreadSeparatorID, anchor: Self.unreadAnchorPoint)
            }
        }
        // 定位后按底部哨兵行实际是否在屏上同步一次“在底部”，否则回到底部按钮可能不出现（015 FR-023，模拟器实测）。
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) {
            setBottomVisible(isBottomSentinelOnScreen)
        }
        return true
    }

    /// 每次跳转都重新高亮并居中目标（稍后执行：等目标行进入列表）。
    private func handleJump(_ request: ChatJumpRequest, proxy: ScrollViewProxy) {
        let target = request.messageID
        highlightedMessageID = target
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) {
            withAnimation(.easeOut(duration: 0.2)) {
                proxy.scrollTo(target, anchor: .center)
            }
        }
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.4) {
            if controller.jumpRequest?.nonce == request.nonce, highlightedMessageID == target {
                highlightedMessageID = nil
            }
        }
    }

    /// 时间线最顶部（倒排列表的末尾）的 1pt 哨兵行：用户向上滚到顶部时出现，触发加载更早历史（017；`List` 懒加载，行出现才会触发）。
    /// 首屏定位完成、没有跳转在进行才允许触发（`ChatOlderHistoryGate`）。
    private func topSentinel(_ proxy: ScrollViewProxy) -> some View {
        Color.clear
            .frame(height: 1)
            .listRowInsets(EdgeInsets())
            .listRowSeparator(.hidden)
            .listRowBackground(Color.clear)
            .accessibilityHidden(true)
            .onAppear { isTopSentinelOnScreen = true; loadOlderHistoryIfNeeded(proxy) }
            .onDisappear { isTopSentinelOnScreen = false }
    }

    private var olderHistoryGateInput: ChatOlderHistoryGate.Input {
        var input = ChatOlderHistoryGate.Input()
        input.isLoadingOlder = isLoadingOlderHistory
        input.isViewingContext = controller.isViewingContext
        input.olderState = controller.olderHistoryState
        input.controllerIsLoading = controller.isLoading
        input.anchorResolved = didResolveUnreadAnchor
        input.jumpInProgress = controller.jumpRequest != nil || controller.isJumping
        input.highlightInProgress = highlightedMessageID != nil
        input.hasToken = authController.session?.token != nil
        input.hasAnchorMessage = controller.displayedMessages.first != nil
        return input
    }

    /// 滚到顶部时加载更早一页：控制器只在 `.more` / `.failed` 时才会请求（加载中、到头不会重复触发）。
    /// 失败后哨兵再次出现（滚离再回来）可重试，不自动循环。
    private func loadOlderHistoryIfNeeded(_ proxy: ScrollViewProxy) {
        guard ChatOlderHistoryGate.mayLoad(olderHistoryGateInput),
              let token = authController.session?.token,
              let anchorID = controller.displayedMessages.first?.id else { return }
        let room = chat.roomID
        isLoadingOlderHistory = true
        olderHistoryTask = Task { @MainActor in
            let added = await controller.loadOlderMessages(token: token)
            isLoadingOlderHistory = false
            // 房间已切换、任务被取消、锚点已不在时间线里：不再动视口。
            @MainActor func anchorStillValid() -> Bool {
                if Task.isCancelled || chat.roomID != room { return false }
                return controller.displayedMessages.contains { $0.id == anchorID }
            }
            guard let added, added > 0, anchorStillValid() else { return }
            // 倒排列表：更早的消息接在列表末尾（屏幕上方），视口不动，不需要滚回原位。
            // 仍停在顶部（一页没把哨兵顶出屏幕）就继续加载。
            try? await Task.sleep(nanoseconds: 150_000_000)
            guard anchorStillValid() else { return }
            if isTopSentinelOnScreen { loadOlderHistoryIfNeeded(proxy) }
        }
    }

    /// 时间线最底部（倒排列表的第一行）的 1pt 哨兵行：可见即“在底部”（iOS 15 没有滚动位置回调，用行的出现 / 消失判断）。
    private var bottomSentinel: some View {
        Color.clear
            .frame(height: 1)
            .id(Self.bottomSentinelID)
            .listRowInsets(EdgeInsets())
            .listRowSeparator(.hidden)
            .listRowBackground(Color.clear)
            .accessibilityHidden(true)
            .onAppear { isBottomSentinelOnScreen = true; setBottomVisible(true) }
            .onDisappear { isBottomSentinelOnScreen = false; setBottomVisible(false) }
    }

    /// 哨兵行出现 / 消失：更新“在底部”，离开底部超过 0.25 秒才显示按钮。
    private func setBottomVisible(_ visible: Bool) {
        guard visible != scrollToLatest.isAtBottom else { return }
        if visible {
            scrollToLatest.bottomAppeared()
            didJumpToFirstUnread = false
            latestButtonTask?.cancel()
            showsLatestButton = false
        } else {
            scrollToLatest.bottomDisappeared()
            latestButtonTask?.cancel()
            latestButtonTask = Task { @MainActor in
                try? await Task.sleep(nanoseconds: 250_000_000)
                guard !Task.isCancelled, !scrollToLatest.isAtBottom else { return }
                showsLatestButton = true
            }
        }
    }

    static var bottomSentinelID: String { "chat.bottom-sentinel" }

    /// “回到底部”按钮是否在屏上：跳转上下文时常驻；普通上翻离开底部时出现。
    var showsBackToLatestButton: Bool {
        controller.isViewingContext || (showsLatestButton && searchState == nil && selection == nil)
    }

    /// “@”按钮抬高的距离：一个 44pt 按钮加上下各 12pt 内边距。
    static let mentionButtonLift: CGFloat = 68

    /// 024：会话里还有未读 @ 时显示“@”按钮；数字随已读水位更新（`ChatListController` 维护），读完消失。
    var showsMentionButton: Bool {
        chat.roomType == .group && searchState == nil && selection == nil && liveChat.unreadMentionCount > 0
    }

    /// 024 FR-008：“@”快捷按钮（原型同款 44pt 玻璃圆钮，右上角未读 @ 数）。点一下跳到下一条未读 @ 并高亮。
    private func mentionButton() -> some View {
        let count = liveChat.unreadMentionCount
        return Button {
            jumpToNextMention()
        } label: {
            V4Icon("at", size: .md)
                .foregroundColor(theme.colors.icon)
                .frame(width: 44, height: 44)
                .background(V4GlassBackground(Circle(), style: .bar))
                .contentShape(Circle())
                .overlay(alignment: .top) {
                    V4Badge(count: count, size: .small)
                        .offset(y: -8)
                        .accessibilityIdentifier("chat.mention-jump.badge")
                }
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .padding(12)
        .accessibilityLabel(RedCodeL10n.string("chat_mention_jump_a11y"))
        .accessibilityValue(RedCodeL10n.format("chat_mention_jump_count_a11y", count))
        .accessibilityIdentifier("chat.mention-jump")
    }

    /// 点“@”按钮：按时间顺序跳到下一条未读 @（已加载的按水位判断，没加载的先去服务端给的最早一条）。
    private func jumpToNextMention() {
        guard let token = authController.session?.token else { return }
        let userID = currentUserID
        let watermark = readReporter.acknowledgedWatermark
        let unread = ChatMentionNavigator.unreadMentionIDs(
            in: controller.displayedMessages,
            currentUserID: userID,
            readUntil: watermark?.date ?? liveChat.lastReadAt,
            readUntilID: watermark?.id
        )
        guard let target = ChatMentionNavigator.nextTarget(
            unreadIDs: unread,
            totalUnread: liveChat.unreadMentionCount,
            lastJumpedID: lastMentionJumpID,
            serverFirstID: liveChat.firstUnreadMentionMessageID
        ) else { return }
        lastMentionJumpID = target
        Task { @MainActor in
            let outcome = await controller.jumpToMessage(messageID: target, token: token)
            if ChatMentionLanding.shouldFallbackToUnread(after: outcome) { lastMentionJumpID = nil }
        }
    }

    /// “回到底部”徽标（015 FR-023）：会话当前未读数（随视口已读递减）。
    var latestButtonBadgeCount: Int {
        max(liveChat.unreadCount, 0)
    }

    /// 回到最新消息（原型 `.scroll-down.glass`）：44pt 玻璃圆钮，右上角会话未读数（`.scroll-down .badge`：20 高、11pt）。
    /// 015 FR-023：会话还有未读、本次离开底部后第一次点击时跳到第一条未读（置于视口上部），再点才回到底部。
    private func backToLatestButton(_ proxy: ScrollViewProxy) -> some View {
        let unread = latestButtonBadgeCount
        return Button {
            if !controller.isViewingContext, !didJumpToFirstUnread, let target = firstUnreadTarget() {
                didJumpToFirstUnread = true
                // 跨度大时行高是估算值，一次 scrollTo 会停在半途（模拟器实测），随后补滚两次。
                proxy.scrollTo(target, anchor: Self.unreadAnchorPoint)
                for delay in [0.3, 0.6] {
                    DispatchQueue.main.asyncAfter(deadline: .now() + delay) {
                        proxy.scrollTo(target, anchor: Self.unreadAnchorPoint)
                    }
                }
                return
            }
            controller.returnToLatestMessages()
            highlightedMessageID = nil
            // 先记下最新页再滚动：上下文期间到达的消息随滚到底部一起看到，不再先计数再清零（审查 L2）。
            scrollToLatest.timelineAppeared(controller.displayedMessages, currentUserID: currentUserID)
            scrollToLatest.jumpedToLatest()
            // 跨度大时行高是估算值，一次 scrollTo 会停在半途（模拟器实测），随后再补滚。
            scrollToBottom(proxy, settleAfter: 0.3)
        } label: {
            V4Icon("down", size: .md)
                .foregroundColor(theme.colors.icon)
                .frame(width: 44, height: 44)
                .background(V4GlassBackground(Circle(), style: .bar))
                .contentShape(Circle())
                .overlay(alignment: .top) {
                    if unread > 0 {
                        V4Badge(count: unread, size: .small)
                            .offset(y: -8)
                            .accessibilityIdentifier("chat.back-to-latest.badge")
                    }
                }
        }
        .buttonStyle(V4PressScaleStyle(scale: 0.92))
        .padding(12)
        .accessibilityLabel(RedCodeL10n.string("chat_back_to_latest"))
        .accessibilityValue(unread > 0 ? RedCodeL10n.format("v4_chat_new_messages_count", unread) : "")
        .accessibilityIdentifier("chat.back-to-latest")
    }

    /// 第一条未读（已读水位之后第一条他人消息）；没有未读时为 nil。
    /// 不按“是否已在视口”过滤：List 行的 onDisappear 不一定及时触发（模拟器实测），已滚走的行可能仍记为可见。
    private func firstUnreadTarget() -> String? {
        let watermark = readReporter.acknowledgedWatermark
        return V4ChatTimeline.firstUnreadID(
            messages: controller.displayedMessages,
            readUntil: watermark?.date,
            readUntilID: watermark?.id,
            unreadCount: liveChat.unreadCount,
            currentUserID: currentUserID
        )
    }

    private func noticeRow<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        content()
            .v4FlippedVertically()
            .listRowInsets(EdgeInsets(top: 0, leading: V4BubbleMetrics.listPadding, bottom: 0, trailing: V4BubbleMetrics.listPadding))
            .listRowSeparator(.hidden)
            .listRowBackground(Color.clear)
    }

    /// 发送者的群内角色标签（群主 / 管理员），普通成员与私聊不显示。
    func senderRoleLabel(senderID: String) -> String? {
        guard chat.roomType == .group, let groupPolicy else { return nil }
        if groupPolicy.ownerID == senderID { return RedCodeL10n.string("v4_chat_role_owner") }
        if groupPolicy.adminIDs.contains(senderID) { return RedCodeL10n.string("v4_chat_role_admin") }
        switch groupMembers.first(where: { $0.userID == senderID })?.role.lowercased() {
        case "owner": return RedCodeL10n.string("v4_chat_role_owner")
        case "admin": return RedCodeL10n.string("v4_chat_role_admin")
        default: return nil
        }
    }

    @ViewBuilder
    private func messageRow(_ message: ChatMessage, layout: V4MessageLayout) -> some View {
        selectableRow(message) {
            bubble(message, layout: layout)
        }
        .v4FlippedVertically()
        .accessibilityIdentifier("chat.message.\(message.id)")
        .id(message.id)
        // 015 FR-021：行出现 / 消失即进出视口（List 按需创建行），视口已读据此只报看到的消息。
        .onAppear { readReporter.rowAppeared(message.id) }
        .onDisappear { readReporter.rowDisappeared(message.id) }
        // 原型消息间距：同组 2pt，换组另加 6pt（由气泡自己的上边距给出）。
        .listRowInsets(EdgeInsets(top: 1, leading: V4BubbleMetrics.listPadding, bottom: 1, trailing: V4BubbleMetrics.listPadding))
        .listRowSeparator(.hidden)
        .listRowBackground(Color.clear)
    }

    /// 多选模式：左侧选择圈（原型 `.selbox`），整行点按切换选择，气泡不响应自身手势；
    /// 普通模式：长按打开 v4 菜单浮层。
    @ViewBuilder
    private func selectableRow<Content: View>(_ message: ChatMessage, @ViewBuilder content: () -> Content) -> some View {
        if let selection {
            let selectable = V4MessageSelection.isSelectable(message)
            HStack(alignment: .bottom, spacing: 10) {
                V4SelectionCircle(isOn: selection.contains(message.id))
                    .opacity(selectable ? 1 : 0)
                    .padding(.bottom, 6)
                content()
                    .allowsHitTesting(false)
                    .brightness(selection.contains(message.id) ? -0.04 : 0)
            }
            .contentShape(Rectangle())
            .onTapGesture {
                guard selectable else { return }
                self.selection?.toggle(message)
            }
            .accessibilityElement(children: .combine)
            .accessibilityAddTraits(selection.contains(message.id) ? [.isButton, .isSelected] : .isButton)
        } else {
            #if canImport(UIKit)
            // iOS 上长按已下沉到 `V4InvertedListPin` 的 `UILongPressGestureRecognizer`，避免每行竞争型 SwiftUI 长按抢占滚动。
            content()
                .accessibilityAction(named: Text(verbatim: RedCodeL10n.string("chat_message_actions"))) {
                    openActions(for: message)
                }
                .v4SecondaryClickTarget(secondaryClicks, id: message.id) { openActions(for: message) }
            #else
            content()
                .simultaneousGesture(
                    LongPressGesture(minimumDuration: 0.35).onEnded { _ in openActions(for: message) }
                )
                .accessibilityAction(named: Text(verbatim: RedCodeL10n.string("chat_message_actions"))) {
                    openActions(for: message)
                }
                .v4SecondaryClickTarget(secondaryClicks, id: message.id) { openActions(for: message) }
            #endif
        }
    }

    /// 时间线里的一条消息气泡（菜单浮层、置顶列表、已读详情的预览也用它，传 nil 布局按单条显示）。
    func bubble(_ message: ChatMessage, layout: V4MessageLayout?) -> MessageBubble {
        let isSelf = message.senderID == currentUserID
        let showsName = layout?.showsSenderName ?? (chat.roomType == .group && !isSelf)
        return MessageBubble(
            message: message,
            isSelf: isSelf,
            roomID: chat.roomID,
            token: authController.session?.token,
            mediaAPI: mediaAPI,
            attachmentCache: attachmentCache,
            pollController: controller.polls,
            resolveAttachment: { attachment in
                guard let token = authController.session?.token else { return nil }
                return try await controller.resolveAttachmentFile(
                    messageID: message.id,
                    attachment: attachment,
                    token: token
                )
            },
            resolveThumbnail: { attachment in
                guard let token = authController.session?.token else { return nil }
                return try await controller.resolveAttachmentThumbnail(messageID: message.id, attachment: attachment, token: token)
            },
            onReactionTap: { reactionKey in
                toggleReaction(message, reactionKey: reactionKey)
            },
            currentUserID: currentUserID,
            isGroup: chat.roomType == .group,
            isHighlighted: highlightedMessageID == message.id,
            translation: translation.translation(for: message),
            onToggleTranslation: { translation.toggleCollapsed(messageID: message.id) },
            onRetryTranslation: {
                guard let token = authController.session?.token else { return }
                Task { await translation.retry(messageID: message.id, token: token) }
            },
            onOpenReads: { route = .reads(ChatMessagePushRoute(message: message)) },
            onRetry: { resend(message) },
            uploadProgress: message.status == .sending ? controller.uploadProgressHub.progress(for: message.id) : nil,
            onCancelUpload: { controller.cancelUpload(messageID: message.id) },
            previewMessages: controller.displayedMessages,
            onSenderTap: senderTapHandler(senderID: message.senderID, isSelf: isSelf),
            senderDisplayName: PeerAccountPresentation.senderName(senderDisplayName(senderID: message.senderID, rawName: message.senderName), accountDeleted: message.senderAccountDeleted),
            quoteSenderName: { quoted in senderDisplayName(senderID: quoted.senderID, rawName: quoted.senderName) },
            messageSenderName: { senderDisplayName(senderID: $0.senderID, rawName: $0.senderName) },
            onEntityCopied: { toastMessage = RedCodeL10n.string("chat_copied") },
            onReedit: layout != nil && controller.recalledDrafts[message.id] != nil ? { reeditRecalled(message) } : nil,
            onOpenGroupAnnouncement: chat.roomType == .group && makeGroupManagementController != nil
                ? { route = .groupAnnouncement }
                : nil,
            layout: layout,
            senderMember: groupMembers.first { $0.userID == message.senderID },
            senderRoleLabel: showsName ? senderRoleLabel(senderID: message.senderID) : nil,
            currentUserName: authController.session?.user.displayName ?? "",
            currentUserMentionKeys: mentionKeys,
            mentionMemberResolver: message.mentionedUserIDs.isEmpty ? nil : { token in
                GroupMention.memberUserID(
                    forToken: token, mentionedUserIDs: message.mentionedUserIDs, members: groupMembers
                )
            },
            onMentionTap: message.mentionedUserIDs.isEmpty || chat.roomType != .group ? nil : { userID in
                openMentionedMember(userID: userID)
            },
            forwardText: message.forwardSource.map {
                V4ForwardLabel.text(
                    for: $0,
                    remarks: contactsController.friendRemarks,
                    profileAdminOnly: contactsController.groupMemberProfileAdminOnly
                )
            },
            avatarContext: avatarContext,
            isSearchCurrent: layout != nil && searchState?.currentID == message.id
        )
    }

    /// 浮层 / 列表里的单条预览（无合并排版，非交互，不带搜索高亮）。
    func previewBubble(_ message: ChatMessage) -> some View {
        bubble(message, layout: nil)
            .environment(\.v4SearchHighlight, nil)
    }

    /// 长按菜单可复制的链接（去重，最多 3 条，避免菜单过长）。
    static func copyableLinks(in message: ChatMessage) -> [String] {
        var seen: Set<String> = []
        return TextEntities.find(in: message.content)
            .filter { $0.kind == .url }
            .map(\.text)
            .filter { seen.insert($0).inserted }
            .prefix(3)
            .map { $0 }
    }

    /// 点消息列表空白处（含点气泡）：收起键盘与表情 / 附件面板、关闭 @ 候选（同 Telegram）。
    func dismissInputPanels() {
        dismissMentionSuggestions()
        hideKeyboard()
        if showEmojiPalette || showMorePanel {
            withAnimation(V4Motion.eased(0.24)) {
                showEmojiPalette = false
                showMorePanel = false
            }
        }
    }

    /// 滚到最新一条。`settleAfter`：跨度大时行高是估算值，一次滚不到位，稍后再对齐两次。
    func scrollToBottom(_ proxy: ScrollViewProxy, settleAfter delay: TimeInterval? = nil) {
        // 滚到底部哨兵行（倒排列表的第一行，在最新一条下面 1pt），哨兵行可见即“在底部”，回到底部按钮随之收起。
        guard !controller.displayedMessages.isEmpty else {
            return
        }
        let lastID = Self.bottomSentinelID
        // 刚进会话的首屏窗口内不带动画；之后（本人发出、点按钮回到最新）带动画滚过去。
        let animated = initialScrollDeadline.map { Date() >= $0 } ?? true
        func scroll() {
            if animated {
                withAnimation(.easeOut(duration: 0.2)) { proxy.scrollTo(lastID, anchor: Self.visualBottom) }
            } else {
                var transaction = Transaction()
                transaction.disablesAnimations = true
                withTransaction(transaction) { proxy.scrollTo(lastID, anchor: Self.visualBottom) }
            }
        }
        DispatchQueue.main.async { scroll() }
        if let delay {
            for settle in [delay, delay * 2] {
                DispatchQueue.main.asyncAfter(deadline: .now() + settle) { scroll() }
            }
        }
    }

    /// 底部面板正在收起时直接切换 sheet / push 会被系统丢弃，延迟到收起动画之后。
    func afterSheetDismiss(_ work: @escaping () -> Void) {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: work)
    }

    // MARK: 推入页面

    /// 目的地只依赖推入时的快照与长期存在的依赖，不回查聊天页的消息列表（见 `ChatMessagePushRoute`）。
    @ViewBuilder
    func forwardDestination(for route: ChatForwardRoute) -> some View {
        if let chatServices, !route.messageIDs.isEmpty {
            V4ForwardView(
                authController: authController,
                controller: makeForwardController(chatServices: chatServices, route: route),
                context: avatarContext,
                onClose: { self.route = nil },
                onDone: { count in finishForward(count: count) }
            )
            .v4Theme(theme)
        } else {
            EmptyView()
        }
    }

    private func finishForward(count: Int) {
        route = nil
        selection = nil
        toastMessage = RedCodeL10n.format("v4_forward_done", count)
    }

    private func makeForwardController(chatServices: ChatServices, route: ChatForwardRoute) -> MessageForwardController {
        let detail = controller
        let list = chatListController
        let auth = authController
        let reload: @MainActor () async throws -> [ChatSummary] = {
            guard let token = auth.session?.token else { return list.chats }
            try await list.refreshChats(token: token)
            return list.chats
        }
        // 附言：转发只在明文模式下可用，附言同样走明文发送。
        let sendNote: (@MainActor (String, String, String) async throws -> ChatMessage?)?
        var translateNote: (@MainActor (String, String, String) async throws -> SendTranslationPayload)?
        var sendTranslatedNote: (@MainActor (String, SendTranslationPayload, String) async throws -> ChatMessage?)?
        if chatServices.isEndToEndEncrypted() {
            sendNote = nil
        } else {
            sendNote = { roomID, text, token in
                try await detail.sendPlainNote(toRoomID: roomID, content: text, token: token)
            }
            // 附言发送前翻译：目标会话是收藏夹（自己）时不翻译；语言对取当前默认语对（还没有按目标会话取语言对的接口）。
            let sendTranslation = sendTranslation
            let entitlements = entitlementsSnapshot
            let keepOriginal = accountSettingsSnapshot?.translateKeepOriginal ?? true
            let tier = sendTranslationTier
            let active = SendTranslationPolicy.isActive(tier: tier, optionalOn: sendTranslation.optionalOn)
            if active {
                translateNote = { roomID, text, token in
                    if list.chats.first(where: { $0.roomID == roomID })?.roomType == .favorite {
                        return SendTranslationPayload(content: text.trimmingCharacters(in: .whitespacesAndNewlines))
                    }
                    let target = SendTranslationPolicy.pair(entitlements).target
                    switch await sendTranslation.prepare(original: text, target: target, keepOriginal: keepOriginal, token: token) {
                    case .send(let payload):
                        return payload
                    case .needsDisclosure:
                        throw ForwardNoteTranslationError(message: RedCodeL10n.string("chat_forward_note_translation_disclosure"))
                    case .blocked:
                        throw ForwardNoteTranslationError(
                            message: TranslationStrings.failureText(sendTranslation.failure ?? .unknown)
                        )
                    }
                }
                sendTranslatedNote = { roomID, payload, token in
                    try await detail.sendPlainNote(
                        toRoomID: roomID, content: payload.content, originalText: payload.originalText, token: token
                    )
                }
            }
        }
        let onSent: @MainActor (ChatMessage) -> Void = { sent in
            try? list.applyIncomingMessage(sent, currentUserID: auth.session?.user.id)
        }
        return MessageForwardController(
            api: chatServices.actions,
            sourceRoomID: chat.roomID,
            messageIDs: route.messageIDs,
            messagePreview: route.previewText,
            chats: list.chats,
            reloadChats: reload,
            sendNote: sendNote,
            translateNote: translateNote,
            sendTranslatedNote: sendTranslatedNote,
            onSent: onSent
        )
    }

    @ViewBuilder
    func readsDestination(for route: ChatMessagePushRoute) -> some View {
        if let chatServices, let rooms = chatServices.rooms, let message = route.message {
            V4MessageReadsPage(
                authController: authController,
                controller: MessageReadsController(
                    api: chatServices.actions,
                    loadMembers: { roomID, token in try await rooms.listMembers(roomID: roomID, token: token) },
                    roomID: chat.roomID,
                    messageID: route.messageID,
                    senderID: route.senderID
                ),
                message: message,
                isGroup: chat.roomType == .group,
                peer: chat.roomType == .group ? nil : (
                    userID: chat.friendUserID,
                    name: peerDisplayName,
                    objectKey: chat.avatarObjectKey,
                    avatarURL: chat.avatarURL
                ),
                remarks: contactsController.friendRemarks,
                context: avatarContext,
                onClose: { self.route = nil }
            ) {
                previewBubble(message)
            }
            .v4Theme(theme)
        } else {
            EmptyView()
        }
    }

    /// 私聊对方显示名：好友备注优先。
    var peerDisplayName: String {
        if let id = chat.friendUserID,
           let remark = contactsController.friendRemarks[id]?.trimmingCharacters(in: .whitespacesAndNewlines),
           !remark.isEmpty {
            return remark
        }
        return chatTitle
    }
}

/// 空会话问候（011 T052，审查发现 9）：收藏夹只显示表情不发送；对方已注销不发；已发出一次后不再发。
enum V4EmptyChatGreeting {
    static func canSend(roomType: ChatType, isSignedIn: Bool, peerAccountDeleted: Bool, alreadySent: Bool) -> Bool {
        isSignedIn && roomType != .favorite && !peerAccountDeleted && !alreadySent
    }
}
