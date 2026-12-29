package com.redcode.im.androidapp

import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.test.*
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.*
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupOperationLogsPage
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.Assert.*
import org.junit.Assume.assumeTrue
import org.junit.Rule
import org.junit.Test

/** Opt-in demo test: concurrent writes are restricted to the newly returned temporary group. */
class GroupOperationLogsConcurrentApiTest {
    @get:Rule val composeRule = createComposeRule()

    @Test fun newerLogsAppearAfterExplicitRefreshWithoutShiftingOlderPages() {
        val args = InstrumentationRegistry.getArguments()
        assumeTrue("Requires explicit demo write opt-in", args.getString("allowDemoWrites") == "true")
        val expectedOwner = requireNotNull(args.getString("expectedAccountName"))
        val expectedFriend = requireNotNull(args.getString("expectedApplicantAccountName"))
        require(expectedOwner.startsWith("a4gra", ignoreCase = true))
        require(expectedFriend.startsWith("a4grb", ignoreCase = true))
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        fun persistedSession() = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value
        val original = requireNotNull(persistedSession())
        require(original.user.accountName.equals(expectedOwner, ignoreCase = true))
        val token = original.tokens.accessToken
        val api = APIClient(RedCodeEnvironment("https://demo-api.example.com", "wss://demo-api.example.com/ws"))
        val remote = HttpRoomRemoteDataSource(api)
        val friend = http {
            val owner = HttpAuthRemoteDataSource(api).me(token)
            require(owner.id == original.user.id && owner.username.equals(expectedOwner, ignoreCase = true))
            HttpFriendRemoteDataSource(api).fetchFriends(token)
                .single { it.user.username.equals(expectedFriend, ignoreCase = true) }
        }
        try {
            val room = http {
                remote.createGroup("A4 并发分页验收 ${System.currentTimeMillis()}", "仅本轮可清理验收群", listOf(friend.user.id), token)
            }
            try {
                val ruleIds = http {
                    (1..23).map { index -> remote.createRule(room.id, "原始规则 $index", "原有分页基线 $index", token).id }.toSet()
                }
                val originalLogs = http { remote.listOperationLogs(room.id, 100, 0, token).map { it.toDomain() } }
                assertEquals(23, originalLogs.size)
                assertEquals(ruleIds, originalLogs.mapNotNull { it.ruleId }.toSet())
                val originalIds = originalLogs.map { it.id }
                assertEquals(originalIds.size, originalIds.toSet().size)
                val repository = LogsRepository(remote, token, room.toDomain())
                val viewModel = GroupManagementViewModel(repository, EmptyContacts())
                composeRule.setContent {
                    val state by viewModel.uiState.collectAsState()
                    V4TestTheme { V4GroupOperationLogsPage(state, viewModel, {}) }
                }
                composeRule.runOnIdle { viewModel.selectRoom(room.toDomain()) }
                await { !viewModel.uiState.value.isLoading && viewModel.uiState.value.logs.size == 20 }
                assertEquals(originalIds.take(20), viewModel.uiState.value.logs.map { it.id })
                assertTrue(viewModel.uiState.value.canLoadMoreLogs)
                assertEquals(listOf<String?>(null), repository.cursors.toList())

                val concurrentRules = http {
                    (1..2).map { index -> remote.createRule(room.id, "并发新增规则 $index", "首页之后写入 $index", token).id }.toSet()
                }
                val currentLogs = http { remote.listOperationLogs(room.id, 100, 0, token).map { it.toDomain() } }
                val inserted = currentLogs.filter { it.ruleId in concurrentRules }.map { it.id }.toSet()
                assertEquals(2, inserted.size)
                assertEquals(originalIds.toSet() + inserted, currentLogs.map { it.id }.toSet())
                assertTrue(viewModel.uiState.value.logs.none { it.id in inserted })
                loadMore()
                await { !viewModel.uiState.value.isLogsLoading && !viewModel.uiState.value.canLoadMoreLogs }
                assertEquals(originalIds, viewModel.uiState.value.logs.map { it.id })
                assertEquals(23, viewModel.uiState.value.logs.map { it.id }.toSet().size)
                assertEquals(2, repository.cursors.size)
                assertFalse(repository.cursors[1].isNullOrBlank())
                assertEquals(originalIds, repository.pageIds.take(2).flatten())
                assertEquals(23, repository.pageIds.take(2).flatten().toSet().size)
                assertRows(originalIds)
                inserted.forEach { composeRule.onNodeWithTag("group-log-$it").assertDoesNotExist() }
                composeRule.onNodeWithTag("group-logs-error").assertDoesNotExist()
                captureUiAlignmentEvidence("live-demo-logs-concurrent-older-pages")

                composeRule.onNodeWithTag("group-page-refresh").performClick()
                await { !viewModel.uiState.value.isLoading && viewModel.uiState.value.logs.any { it.id in inserted } }
                assertTrue(viewModel.uiState.value.logs.map { it.id }.containsAll(inserted))
                assertNull(repository.cursors.last())
                loadMore()
                await { !viewModel.uiState.value.isLogsLoading && !viewModel.uiState.value.canLoadMoreLogs }
                val refreshedIds = viewModel.uiState.value.logs.map { it.id }
                assertEquals(currentLogs.map { it.id }, refreshedIds)
                assertEquals(25, refreshedIds.toSet().size)
                assertEquals(currentLogs.map { it.id }, repository.pageIds.drop(2).flatten())
                assertEquals(25, repository.pageIds.drop(2).flatten().toSet().size)
                assertRows(refreshedIds)
                composeRule.onNodeWithTag("group-logs-error").assertDoesNotExist()
                composeRule.onNodeWithTag("group-logs-load-more").assertDoesNotExist()
                captureUiAlignmentEvidence("live-demo-logs-concurrent-refreshed")
            } finally {
                http {
                    val cleanupRoom = remote.getRoom(room.id, token)
                    require(cleanupRoom.id == room.id && cleanupRoom.ownerId == original.user.id)
                    remote.dissolveRoom(room.id, token)
                    assertFalse(remote.listRooms(token).any { it.id == room.id })
                }
            }
        } finally {
            // Compare every session field without leaking token values in assertion diagnostics.
            assertTrue("Persisted owner session changed", original == persistedSession())
        }
    }

    private fun loadMore() {
        composeRule.onNodeWithTag("group-logs-list").performScrollToNode(hasTestTag("group-logs-load-more"))
        composeRule.onNodeWithTag("group-logs-load-more").assertIsEnabled().performClick()
    }
    private fun assertRows(ids: List<String>) {
        val list = composeRule.onNodeWithTag("group-logs-list")
        ids.forEach { id ->
            list.performScrollToNode(hasTestTag("group-log-$id"))
            composeRule.onNodeWithTag("group-log-$id").assertIsDisplayed()
        }
    }
    private fun await(condition: () -> Boolean) = composeRule.waitUntil(30_000, condition)
    private fun <T> http(block: suspend () -> T): T = runBlocking { withTimeout(90_000) { block() } }

    private class EmptyContacts : ContactsRepository {
        override val contacts = flowOf(emptyList<Contact>())
        override suspend fun search(query: String) = emptyList<Contact>()
        override suspend fun addLocalContact(contact: Contact) = Unit
    }
    private class LogsRepository(private val remote: HttpRoomRemoteDataSource, private val token: String, room: RoomInfo) : RoomRepository {
        override val rooms = flowOf(listOf(room))
        val cursors = java.util.concurrent.CopyOnWriteArrayList<String?>()
        val pageIds = java.util.concurrent.CopyOnWriteArrayList<List<String>>()
        override suspend fun listOperationLogsPage(roomId: String, limit: Int, cursor: String?): GroupOperationLogPage {
            cursors.add(cursor)
            val response = remote.listOperationLogsPage(roomId, limit, cursor, token)
            pageIds.add(response.logs.map { it.id })
            return GroupOperationLogPage(response.logs.map { it.toDomain() }, response.nextCursor, requireNotNull(response.hasMore))
        }
        override suspend fun getRoom(roomId: String) = remote.getRoom(roomId, token).toDomain()
        override suspend fun refreshMembers(roomId: String) = remote.listMembers(roomId, token).map { it.toDomain() }
        override suspend fun createGroup(name: String, description: String?, memberIds: List<String>) = error("unused")
        override suspend fun updateRoom(roomId: String, name: String?, description: String?) = error("unused")
        override suspend fun dissolveRoom(roomId: String) = error("unused")
        override suspend fun leaveRoom(roomId: String) = error("unused")
    }
}
