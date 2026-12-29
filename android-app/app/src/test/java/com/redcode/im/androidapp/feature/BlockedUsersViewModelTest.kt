package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.data.blocked.BlockedRepository
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class BlockedUsersViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun refresh_loadsBlockedUsers() =
        runTest {
            val viewModel = BlockedUsersViewModel(FakeBlockedRepository(users()))

            viewModel.refresh()
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertFalse(state.isLoading)
            assertNull(state.errorMessage)
            assertEquals(2, state.users.size)
            assertEquals("Pixel 8 Pro", state.users.first().displayName)
        }

    @Test
    fun refresh_failureExposesErrorAndRetryRecovers() =
        runTest {
            val repository = FailingBlockedRepository("网络不可用", users())
            val viewModel = BlockedUsersViewModel(repository)

            viewModel.refresh()
            advanceUntilIdle()

            assertEquals("网络不可用", viewModel.uiState.value.errorMessage)

            repository.fail = false
            viewModel.refresh()
            advanceUntilIdle()

            assertNull(viewModel.uiState.value.errorMessage)
            assertEquals(2, viewModel.uiState.value.users.size)
        }

    @Test
    fun unblock_removesUserAndShowsSuccess() =
        runTest {
            val viewModel = BlockedUsersViewModel(FakeBlockedRepository(users()))

            viewModel.refresh()
            advanceUntilIdle()
            viewModel.unblock("user-1")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(1, state.users.size)
            assertEquals("user-2", state.users.single().userId)
            assertEquals("已解除黑名单，对方可以重新向你发送好友申请。", state.successMessage)
        }

    @Test
    fun unblock_failureKeepsListAndShowsError() =
        runTest {
            val repository = FailingUnblockRepository("解除失败，请稍后重试。", users())
            val viewModel = BlockedUsersViewModel(repository)

            viewModel.refresh()
            advanceUntilIdle()
            viewModel.unblock("user-1")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals(2, state.users.size)
            assertEquals("解除失败，请稍后重试。", state.errorMessage)
        }

    private fun users(): List<BlockedUser> =
        listOf(
            BlockedUser(
                userId = "user-1",
                username = "pixel8",
                nickname = "Pixel 8 Pro",
            ),
            BlockedUser(
                userId = "user-2",
                username = "mimix2s",
                nickname = "Mi MIX 2S",
            ),
        )

    private class FakeBlockedRepository(
        private val result: List<BlockedUser>,
    ) : BlockedRepository {
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun listBlocked(): List<BlockedUser> = result

        override suspend fun blockUser(userId: String) = Unit

        override suspend fun unblockUser(userId: String) = Unit
    }

    private class FailingBlockedRepository(
        private val failureMessage: String,
        private val result: List<BlockedUser>,
    ) : BlockedRepository {
        var fail = true
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun listBlocked(): List<BlockedUser> {
            if (fail) throw IllegalArgumentException(failureMessage)
            return result
        }

        override suspend fun blockUser(userId: String) = Unit

        override suspend fun unblockUser(userId: String) = Unit
    }

    private class FailingUnblockRepository(
        private val failureMessage: String,
        private val result: List<BlockedUser>,
    ) : BlockedRepository {
        private val _session = MutableStateFlow<AuthSession?>(null)
        override val session: StateFlow<AuthSession?> = _session

        override suspend fun listBlocked(): List<BlockedUser> = result

        override suspend fun blockUser(userId: String) = Unit

        override suspend fun unblockUser(userId: String) {
            throw IllegalArgumentException(failureMessage)
        }
    }
}
