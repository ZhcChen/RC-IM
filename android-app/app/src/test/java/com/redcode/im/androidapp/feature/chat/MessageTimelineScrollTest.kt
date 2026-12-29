package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import java.io.File
import org.junit.Assert.assertFalse
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class MessageTimelineScrollTest {
    // 时间线是倒排列表：第 0 项是最新一条，贴在视口底部；`scrollToItem(index, 0)` 把该项放在底部，负偏移往上抬。

    @Test
    fun topAlignmentLiftsItemToViewportTop() {
        // 视口可用高度 1851，行高 239：顶边对齐视口顶部要把它从底边抬 1612。
        assertEquals(-1612, timelineItemScrollOffset(itemSize = 239, availableHeight = 1851, align = 0f))
    }

    @Test
    fun centerAlignmentLiftsItemHalfOfFreeSpace() {
        assertEquals(-806, timelineItemScrollOffset(itemSize = 239, availableHeight = 1851, align = 0.5f))
    }

    @Test
    fun itemTallerThanViewportShowsItsTopWhenTopAligned() {
        // 比视口高 400 的项：底边滚出 400，露出顶边。
        assertEquals(400, timelineItemScrollOffset(itemSize = 2251, availableHeight = 1851, align = 0f))
    }

    @Test
    fun latestThreeItemsCountAsNearBottom() {
        assertTrue(isNearReversedTimelineBottom(firstVisibleItemIndex = 0))
        assertTrue(isNearReversedTimelineBottom(firstVisibleItemIndex = 2))
    }

    @Test
    fun positionAlreadyAwayFromBottomDoesNotFollowNewItems() {
        assertFalse(isNearReversedTimelineBottom(firstVisibleItemIndex = 3))
        assertFalse(isNearReversedTimelineBottom(firstVisibleItemIndex = 40))
    }

    @Test
    fun firstRemoteChangeAppliesImmediately() {
        assertEquals(0L, remoteTimelineApplyDelayMs(nowMs = 5_000, lastApplyAtMs = 0))
        assertEquals(0L, remoteTimelineApplyDelayMs(nowMs = 5_000, lastApplyAtMs = 4_000))
        assertEquals(0L, remoteTimelineApplyDelayMs(nowMs = 5_000, lastApplyAtMs = 5_000 - REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS))
    }

    @Test
    fun burstOfRemoteChangesWaitsOutTheMinimumInterval() {
        assertEquals(REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS - 40, remoteTimelineApplyDelayMs(nowMs = 5_040, lastApplyAtMs = 5_000))
        assertEquals(REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS, remoteTimelineApplyDelayMs(nowMs = 5_000, lastApplyAtMs = 5_000))
        // 时钟回拨不会等超过一个间隔。
        assertEquals(REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS, remoteTimelineApplyDelayMs(nowMs = 4_000, lastApplyAtMs = 5_000))
    }

    @Test
    fun olderHistoryLoadsBeforeReachingTheOldestLoadedItem() {
        // 100 项，视口最上面是第 59 项（离最早一条还差 40 项，约三屏），正往更早方向滚：开始加载。
        assertEquals(40, HISTORY_PREFETCH_ITEMS)
        assertTrue(shouldLoadOlderHistory(totalItemsCount = 100, lastVisibleItemIndex = 59, scrollingTowardOlder = true))
        assertTrue(shouldLoadOlderHistory(totalItemsCount = 100, lastVisibleItemIndex = 99, scrollingTowardOlder = true))
        assertFalse(shouldLoadOlderHistory(totalItemsCount = 100, lastVisibleItemIndex = 58, scrollingTowardOlder = true))
    }

    @Test
    fun olderHistoryDoesNotLoadWithoutScrollingTowardOlder() {
        // 首屏内容不满一屏、或往新消息方向滚经过顶部附近，都不加载。
        assertFalse(shouldLoadOlderHistory(totalItemsCount = 5, lastVisibleItemIndex = 4, scrollingTowardOlder = false))
        assertFalse(shouldLoadOlderHistory(totalItemsCount = 0, lastVisibleItemIndex = -1, scrollingTowardOlder = true))
        assertFalse(shouldLoadOlderHistory(totalItemsCount = 100, lastVisibleItemIndex = -1, scrollingTowardOlder = true))
    }

    @Test
    fun cachedTimelineShowsBeforeRefreshOnlyWithoutUnread() {
        assertTrue(shouldRevealCachedTimelineEarly(openedWithUnread = false))
        assertFalse(shouldRevealCachedTimelineEarly(openedWithUnread = true))
    }

    @Test
    fun cachedMessagesAreNotHiddenByLoadingOrFailure() {
        // 本机有消息：等时间线落点后显示，不看刷新是否还在进行 / 是否失败。
        assertEquals(
            InitialTimelinePhase.Positioning,
            nextInitialTimelinePhase(InitialTimelinePhase.Loading, isLoading = true, hasError = false, messagesEmpty = false),
        )
        assertEquals(
            InitialTimelinePhase.Positioning,
            nextInitialTimelinePhase(InitialTimelinePhase.Loading, isLoading = false, hasError = true, messagesEmpty = false),
        )
    }

    @Test
    fun revealedTimelineStaysRevealedDuringBackgroundRetry() {
        assertEquals(
            InitialTimelinePhase.Revealed,
            nextInitialTimelinePhase(InitialTimelinePhase.Revealed, isLoading = true, hasError = false, messagesEmpty = false),
        )
        assertEquals(
            InitialTimelinePhase.Revealed,
            nextInitialTimelinePhase(InitialTimelinePhase.Revealed, isLoading = false, hasError = true, messagesEmpty = false),
        )
    }

    @Test
    fun emptyCacheShowsLoadingThenFailureOrEmptyState() {
        assertEquals(
            InitialTimelinePhase.Loading,
            nextInitialTimelinePhase(InitialTimelinePhase.Loading, isLoading = true, hasError = false, messagesEmpty = true),
        )
        assertEquals(
            InitialTimelinePhase.Failure,
            nextInitialTimelinePhase(InitialTimelinePhase.Loading, isLoading = false, hasError = true, messagesEmpty = true),
        )
        // 重试期间回到加载中；空会话加载完直接显示空态。
        assertEquals(
            InitialTimelinePhase.Loading,
            nextInitialTimelinePhase(InitialTimelinePhase.Failure, isLoading = true, hasError = false, messagesEmpty = true),
        )
        assertEquals(
            InitialTimelinePhase.Revealed,
            nextInitialTimelinePhase(InitialTimelinePhase.Loading, isLoading = false, hasError = false, messagesEmpty = true),
        )
    }

    @Test
    fun failedInitialRefreshRetriesOnlyWhenConnectionComesBack() {
        val hidden = com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Hidden
        val waiting = com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.WaitingForNetwork
        val connecting = com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Connecting
        assertTrue(shouldRetryInitialMessagesOnConnectionChange(waiting, hidden, initialMessagesFailed = true))
        assertTrue(shouldRetryInitialMessagesOnConnectionChange(connecting, hidden, initialMessagesFailed = true))
        // 进入页面时连接本来就正常、没有失败、或连接还没恢复：都不重试。
        assertFalse(shouldRetryInitialMessagesOnConnectionChange(hidden, hidden, initialMessagesFailed = true))
        assertFalse(shouldRetryInitialMessagesOnConnectionChange(waiting, hidden, initialMessagesFailed = false))
        assertFalse(shouldRetryInitialMessagesOnConnectionChange(waiting, connecting, initialMessagesFailed = true))
        assertFalse(shouldRetryInitialMessagesOnConnectionChange(hidden, waiting, initialMessagesFailed = true))
    }

    @Test
    fun messagesBroughtBackByInitialRefreshAreNotLiveArrivals() {
        // 首屏落点前：本机缓存过期、刷新补回的一批消息不能触发跟随，否则落点后被拉回底部、错过第一条未读。
        assertFalse(shouldTreatAsLiveArrival(initialPositioned = false, refreshLandingPending = false))
        // 缓存先显示、刷新落点还没做：同样交给落点。
        assertFalse(shouldTreatAsLiveArrival(initialPositioned = true, refreshLandingPending = true))
        assertTrue(shouldTreatAsLiveArrival(initialPositioned = true, refreshLandingPending = false))
    }

    @Test
    fun unreadAtOpenAlsoTrustsLocalLiveSummary() {
        val opened = ChatSummary(roomId = "r", title = "t", roomType = ChatRoomType.Group, lastMessagePreview = "")
        // 入口摘要是临时拼的（未读 0），本机会话库里有未读 / 未读 @：算有未读。
        assertTrue(hasUnreadAtOpen(opened, opened.copy(unreadCount = 3)))
        assertTrue(hasUnreadAtOpen(opened, opened.copy(unreadMentionCount = 1)))
        assertTrue(hasUnreadAtOpen(opened.copy(unreadCount = 1), null))
        assertTrue(hasUnreadAtOpen(opened.copy(unreadMentionCount = 1), opened))
        // 两处都没有，或本机库还没读出：按无未读处理。
        assertFalse(hasUnreadAtOpen(opened, opened))
        assertFalse(hasUnreadAtOpen(opened, null))
    }

    @Test
    fun confirmedOwnMessageDoesNotReplayEntryAnimation() {
        // 待发的 local-1 被确认成 m9：m9 不是新消息；同一批里对方的 m8 仍然播放。
        assertEquals(
            setOf("m8"),
            messageEntryAnimationIds(newIds = setOf("m8", "m9"), removedIds = setOf("local-1"), selfSentIds = setOf("m3", "m9")),
        )
        // 没有待发条目消失时（例如本人在另一台设备发的消息），照常播放。
        assertEquals(
            setOf("m9"),
            messageEntryAnimationIds(newIds = setOf("m9"), removedIds = emptySet(), selfSentIds = setOf("m9")),
        )
    }

    @Test
    fun timelineNearBottomFollowsRemoteMessagesEvenBeforeManualInteraction() {
        assertTrue(
            shouldFollowRemoteMessages(
                forceScrollToBottom = false,
                nearBottom = true,
            ),
        )
    }

    @Test
    fun manualTimelineScrollRestoresNearBottomRemoteFollowing() {
        assertTrue(
            shouldFollowRemoteMessages(
                forceScrollToBottom = false,
                nearBottom = true,
            ),
        )
        assertFalse(
            shouldFollowRemoteMessages(
                forceScrollToBottom = false,
                nearBottom = false,
            ),
        )
    }

    @Test
    fun localMessageForcesFollowingWithoutTimelineInteraction() {
        assertTrue(
            shouldFollowRemoteMessages(
                forceScrollToBottom = true,
                nearBottom = false,
            ),
        )
    }

    @Test
    fun remoteTimelineMutationRefreshesRenderedSnapshotWithoutUserInteraction() {
        assertFalse(
            shouldRefreshRenderedTimeline(
                renderedTimelineIsEmpty = false,
                hasLocalTimelineMutation = false,
                hasRemoteTimelineMutation = false,
            ),
        )
        assertTrue(
            shouldRefreshRenderedTimeline(
                renderedTimelineIsEmpty = false,
                hasLocalTimelineMutation = false,
                hasRemoteTimelineMutation = true,
            ),
        )
    }

    @Test
    fun remoteTimelineMutationIsBatchedAfterInitialPositioning() {
        assertTrue(
            shouldBatchRemoteTimelineMutation(
                isInitialPositioning = false,
                hasLocalTimelineMutation = false,
                hasRemoteTimelineMutation = true,
            ),
        )
        assertFalse(
            shouldBatchRemoteTimelineMutation(
                isInitialPositioning = true,
                hasLocalTimelineMutation = false,
                hasRemoteTimelineMutation = true,
            ),
        )
        assertFalse(
            shouldBatchRemoteTimelineMutation(
                isInitialPositioning = false,
                hasLocalTimelineMutation = true,
                hasRemoteTimelineMutation = true,
            ),
        )
    }

    @Test
    fun staleAttachmentPathIsIgnoredAfterMediaCacheClears() {
        val cachedFile = File.createTempFile("redcode-attachment", ".png")
        try {
            val attachment =
                MessageAttachment(
                    key = "messages/room-1/image.png",
                    name = "image.png",
                    mime = "image/png",
                    localPath = cachedFile.absolutePath,
                )
            val uiState = ChatDetailUiState()

            assertEquals(cachedFile.absolutePath, resolvedAttachmentLocalPath(uiState, attachment, preferThumbnail = false))
            cachedFile.delete()
            assertEquals(null, resolvedAttachmentLocalPath(uiState, attachment, preferThumbnail = false))
        } finally {
            cachedFile.delete()
        }
    }

    @Test
    fun emptyOrLocalMessageMutationRefreshesTimeline() {
        assertTrue(
            shouldRefreshRenderedTimeline(
                renderedTimelineIsEmpty = true,
                hasLocalTimelineMutation = false,
                hasRemoteTimelineMutation = false,
            ),
        )
        assertTrue(
            shouldRefreshRenderedTimeline(
                renderedTimelineIsEmpty = false,
                hasLocalTimelineMutation = true,
                hasRemoteTimelineMutation = false,
            ),
        )
    }
}
