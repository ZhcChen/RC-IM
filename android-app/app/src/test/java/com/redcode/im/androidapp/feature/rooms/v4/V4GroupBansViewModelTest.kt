package com.redcode.im.androidapp.feature.rooms.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.GroupBan
import com.redcode.im.androidapp.core.model.GroupBanPage
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.IOException
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class V4GroupBansViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private fun ban(id: String, nickname: String? = "Nick $id", reason: String? = null, expiresAt: Instant? = null) =
        GroupBan(userId = id, username = "user_$id", nickname = nickname, reason = reason, bannedAt = Instant.parse("2026-12-09T10:00:00Z"), expiresAt = expiresAt)

    /** 按 cursor 返回预设页；`unban` 可注入失败。 */
    private class FakeBans(private val base: RoomRepository = InMemoryRoomRepository()) : RoomRepository by base {
        val pages = ArrayDeque<Result<GroupBanPage>>()
        val requests = mutableListOf<Pair<Int, String?>>()
        val unbanned = mutableListOf<String>()
        var unbanFailure: Throwable? = null

        override suspend fun listBans(roomId: String, limit: Int, cursor: String?): GroupBanPage {
            requests += limit to cursor
            return pages.removeFirst().getOrThrow()
        }

        override suspend fun unbanMember(roomId: String, userId: String) {
            unbanFailure?.let { throw it }
            unbanned += userId
        }
    }

    @Test
    fun loadFirstPageShowsBansAndTotal() = runTest {
        val repo = FakeBans().apply { pages += Result.success(GroupBanPage(listOf(ban("1"), ban("2")), total = 2)) }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        val state = vm.uiState.value
        assertEquals(V4GroupBansUiState.Phase.Loaded, state.phase)
        assertEquals(listOf("1", "2"), state.bans.map { it.userId })
        assertEquals(2L, state.total)
        assertFalse(state.hasMore)
        assertEquals(listOf(V4GroupBansViewModel.PAGE_SIZE to null), repo.requests)
    }

    @Test
    fun emptyListIsLoadedWithNoBans() = runTest {
        val repo = FakeBans().apply { pages += Result.success(GroupBanPage(emptyList())) }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        assertEquals(V4GroupBansUiState.Phase.Loaded, vm.uiState.value.phase)
        assertTrue(vm.uiState.value.bans.isEmpty())
    }

    @Test
    fun loadMoreAppendsNextPageWithCursorAndDedupes() = runTest {
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(ban("1"), ban("2")), total = 3, nextCursor = "c1", hasMore = true))
            pages += Result.success(GroupBanPage(listOf(ban("2"), ban("3")), total = 3, nextCursor = null, hasMore = false))
        }
        val vm = V4GroupBansViewModel("room-1", repo, pageSize = 2)
        vm.load()
        vm.loadMore()
        val state = vm.uiState.value
        assertEquals(listOf("1", "2", "3"), state.bans.map { it.userId })
        assertFalse(state.hasMore)
        assertFalse(state.isLoadingMore)
        assertEquals(listOf(2 to null, 2 to "c1"), repo.requests)
        // 没有更多时不再发请求。
        vm.loadMore()
        assertEquals(2, repo.requests.size)
    }

    @Test
    fun loadMoreFailureKeepsListAndRetrySucceeds() = runTest {
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(ban("1")), total = 2, nextCursor = "c1", hasMore = true))
            pages += Result.failure(IOException("offline"))
            pages += Result.success(GroupBanPage(listOf(ban("2")), total = 2))
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.loadMore()
        assertEquals(listOf("1"), vm.uiState.value.bans.map { it.userId })
        assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.loadMoreError)
        assertTrue(vm.uiState.value.hasMore)
        vm.loadMore()
        assertEquals(listOf("1", "2"), vm.uiState.value.bans.map { it.userId })
        assertNull(vm.uiState.value.loadMoreError)
    }

    @Test
    fun nonAdvancingCursorStopsPagingWithError() = runTest {
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(ban("1")), total = 3, nextCursor = "c1", hasMore = true))
            pages += Result.success(GroupBanPage(listOf(ban("2")), total = 3, nextCursor = "c1", hasMore = true))
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.loadMore()
        assertEquals(listOf("1"), vm.uiState.value.bans.map { it.userId })
        assertTrue(vm.uiState.value.loadMoreError != null)
    }

    @Test
    fun forbiddenFirstPageShowsReadableFailure() = runTest {
        val repo = FakeBans().apply { pages += Result.failure(NetworkFailure(403, "只有群主和管理员可以查看封禁名单", code = 40301)) }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        val phase = vm.uiState.value.phase
        assertTrue(phase is V4GroupBansUiState.Phase.Failed)
        assertTrue((phase as V4GroupBansUiState.Phase.Failed).message.isNotBlank())
        assertTrue(vm.uiState.value.bans.isEmpty())
    }

    @Test
    fun networkFailureOnFirstPageThenRetryLoads() = runTest {
        val repo = FakeBans().apply {
            pages += Result.failure(IOException("offline"))
            pages += Result.success(GroupBanPage(listOf(ban("1")), total = 1))
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        assertEquals(V4GroupBansUiState.Phase.Failed(AppText.string(R.string.network_unstable)), vm.uiState.value.phase)
        vm.load()
        assertEquals(V4GroupBansUiState.Phase.Loaded, vm.uiState.value.phase)
        assertEquals(listOf("1"), vm.uiState.value.bans.map { it.userId })
    }

    @Test
    fun refreshFailureKeepsExistingListAndToasts() = runTest {
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(ban("1")), total = 1))
            pages += Result.failure(IOException("offline"))
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.load()
        assertEquals(V4GroupBansUiState.Phase.Loaded, vm.uiState.value.phase)
        assertEquals(listOf("1"), vm.uiState.value.bans.map { it.userId })
        assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.toast)
    }

    @Test
    fun unbanSuccessRemovesRowAndDecrementsTotal() = runTest {
        val target = ban("2", nickname = "Bob")
        val repo = FakeBans().apply { pages += Result.success(GroupBanPage(listOf(ban("1"), target), total = 2)) }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.unban(target)
        val state = vm.uiState.value
        assertEquals(listOf("2"), repo.unbanned)
        assertEquals(listOf("1"), state.bans.map { it.userId })
        assertEquals(1L, state.total)
        assertNull(state.busyUserId)
        assertEquals(AppText.string(R.string.v4_groups_unban_done, "Bob"), state.toast)
    }

    @Test
    fun unban404TreatedAsAlreadyLiftedAndRefreshesList() = runTest {
        val target = ban("2", nickname = "Bob")
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(ban("1"), target), total = 2))
            pages += Result.success(GroupBanPage(listOf(ban("1")), total = 1))
            unbanFailure = NetworkFailure(404, "该用户未被封禁", code = 40401)
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.unban(target)
        val state = vm.uiState.value
        assertEquals(listOf("1"), state.bans.map { it.userId })
        assertEquals(1L, state.total)
        assertNull(state.busyUserId)
        assertEquals(AppText.string(R.string.v4_groups_unban_already, "Bob"), state.toast)
        assertEquals(2, repo.requests.size)
    }

    @Test
    fun unbanForbiddenKeepsRowAndShowsError() = runTest {
        val target = ban("2")
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(target), total = 1))
            unbanFailure = NetworkFailure(403, "没有权限", code = 40301)
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.unban(target)
        val state = vm.uiState.value
        assertEquals(listOf("2"), state.bans.map { it.userId })
        assertEquals(1L, state.total)
        assertNull(state.busyUserId)
        assertTrue(!state.toast.isNullOrBlank())
    }

    @Test
    fun unbanNetworkFailureKeepsRowAndShowsNetworkError() = runTest {
        val target = ban("2")
        val repo = FakeBans().apply {
            pages += Result.success(GroupBanPage(listOf(target), total = 1))
            unbanFailure = IOException("offline")
        }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.unban(target)
        assertEquals(listOf("2"), vm.uiState.value.bans.map { it.userId })
        assertEquals(AppText.string(R.string.network_unstable), vm.uiState.value.toast)
    }

    @Test
    fun consumeToastClearsMessage() = runTest {
        val repo = FakeBans().apply { pages += Result.success(GroupBanPage(listOf(ban("1")), total = 1)) }
        val vm = V4GroupBansViewModel("room-1", repo)
        vm.load()
        vm.unban(ban("1"))
        assertTrue(vm.uiState.value.toast != null)
        vm.consumeToast()
        assertNull(vm.uiState.value.toast)
    }

    @Test
    fun presentationShowsReasonOperatorAndExpiry() {
        val permanent = GroupBan(userId = "u", username = "u", reason = "spam", bannedAt = Instant.parse("2026-12-09T10:00:00Z"), bannedByNickname = "Owner")
        val lines = V4GroupBanPresentation.detailLines(permanent)
        assertEquals(AppText.string(R.string.v4_groups_bans_reason, "spam"), lines.first())
        assertTrue(lines[1].contains(AppText.string(R.string.v4_groups_bans_by, "Owner")))
        assertEquals(AppText.string(R.string.v4_groups_bans_permanent), lines.last())
        val temporary = permanent.copy(reason = null, expiresAt = Instant.parse("2026-12-20T10:00:00Z"))
        val temporaryLines = V4GroupBanPresentation.detailLines(temporary)
        assertEquals(AppText.string(R.string.v4_groups_bans_no_reason), temporaryLines.first())
        assertTrue(temporaryLines.last().startsWith(AppText.string(R.string.v4_groups_bans_expires, "").trim()))
    }
}
