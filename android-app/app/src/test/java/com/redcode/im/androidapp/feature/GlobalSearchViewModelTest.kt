package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.GlobalSearchViewModel
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchLocalData
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchPerson
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchBody
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchPhase
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchSegment
import com.redcode.im.androidapp.feature.chat.v4.assertLocalized
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchBody
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchEffectiveSegment
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchPhase
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 011 T047：全局搜索分段、300ms 防抖、丢弃过期结果、空状态。 */
@OptIn(ExperimentalCoroutinesApi::class)
class GlobalSearchViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private val now = Instant.parse("2026-12-01T08:00:00Z")
    private val local =
        GlobalSearchLocalData(
            currentUserId = "me",
            chats =
                listOf(
                    ChatSummary(roomId = "d1", title = "Ana López", roomType = ChatRoomType.Direct, lastMessagePreview = "hola", friendUserId = "u-ana", updatedAt = now),
                    ChatSummary(roomId = "g1", title = "Grupo QA", roomType = ChatRoomType.Group, lastMessagePreview = "x", updatedAt = now),
                    ChatSummary(roomId = "fav", title = "fav", roomType = ChatRoomType.Favorite, lastMessagePreview = "", updatedAt = now),
                ),
            friends =
                listOf(
                    Contact(userId = "u-ana", accountName = "ana2026", displayName = "Ana López", nickname = "Ana"),
                    Contact(userId = "u-bob", accountName = "bob_qa", displayName = "Jefe", remark = "Jefe", nickname = "Roberto"),
                    Contact(userId = "u-del", accountName = "anadel", displayName = "Ana borrada", accountDeleted = true),
                ),
            groupMembers =
                mapOf(
                    "g1" to
                        listOf(
                            RoomMember(userId = "u-ana", username = "ana2026", nickname = "Ana"),
                            RoomMember(userId = "u-anita", username = "anita_secret", nickname = "Anabel"),
                            RoomMember(userId = "u-carl", username = "ana_handle", nickname = "Carlos"),
                            RoomMember(userId = "me", username = "me", nickname = "Ana Yo"),
                        ),
                ),
            savedTitle = "Mensajes guardados",
        )

    private fun vm(
        repository: ChatRepository = InMemoryChatRepository(),
        users: (suspend (String) -> List<Contact>)? = null,
        data: GlobalSearchLocalData = local,
    ) = GlobalSearchViewModel(repository, users, { data })

    @Test
    fun localSegments_updateImmediatelyWithoutWaitingForDebounce() =
        runTest {
            val viewModel = vm()
            viewModel.onQueryChange("ana")
            val state = viewModel.uiState.value
            assertEquals(listOf("d1"), state.chats.map { it.roomId })
            // 好友按昵称 / 账号命中，已注销排除；群成员只按昵称（Carlos 的账号 ana_handle 不算），排除自己，好友不重复。
            assertEquals(listOf("u-ana" to GlobalSearchPerson.Kind.Friend, "u-anita" to GlobalSearchPerson.Kind.GroupMember), state.people.map { it.contact.userId to it.kind })
            assertEquals("Grupo QA", state.people[1].groupName)
            assertFalse(state.hasSearched)
            assertTrue(state.results.isEmpty())
        }

    @Test
    fun peopleMatchRemarkAccountAndAtPrefixAndAccentFold() =
        runTest {
            val viewModel = vm()
            viewModel.onQueryChange("jefe")
            assertEquals(listOf("u-bob"), viewModel.uiState.value.people.map { it.contact.userId })
            viewModel.onQueryChange("@bob_q")
            assertEquals(listOf("u-bob"), viewModel.uiState.value.people.map { it.contact.userId })
            viewModel.onQueryChange("LOPEZ")
            assertEquals(listOf("d1"), viewModel.uiState.value.chats.map { it.roomId })
            viewModel.onQueryChange("guardados")
            assertEquals(listOf("fav"), viewModel.uiState.value.chats.map { it.roomId })
        }

    @Test
    fun remoteSearchRunsOnceAfter300msDebounceForLastQuery() =
        runTest {
            val repository = RecordingRepository()
            val userQueries = mutableListOf<String>()
            val viewModel = vm(repository, users = { q -> userQueries += q; listOf(Contact("u-zed", "anaz", "Zed")) })
            viewModel.onQueryChange("an")
            advanceTimeBy(200)
            viewModel.onQueryChange("ana")
            advanceTimeBy(299)
            runCurrent()
            assertTrue("防抖内不应请求", repository.queries.isEmpty())
            advanceTimeBy(2)
            runCurrent()
            advanceUntilIdle()
            assertEquals(listOf("ana"), repository.queries)
            assertEquals(listOf("ana"), userQueries)
            val state = viewModel.uiState.value
            assertTrue(state.hasSearched)
            assertEquals(listOf("u-zed"), state.usernames.map { it.contact.userId })
            assertEquals(listOf("m-ana"), state.results.map { it.id })
        }

    @Test
    fun staleResultsAreDroppedWhenQueryChanges() =
        runTest {
            val first = CompletableDeferred<List<GlobalMessageSearchResult>>()
            val repository = RecordingRepository(gate = mapOf("hola" to first))
            val viewModel = vm(repository)
            viewModel.onQueryChange("hola")
            advanceTimeBy(301)
            runCurrent()
            assertEquals(listOf("hola"), repository.queries)
            viewModel.onQueryChange("adios")
            // 旧请求晚到：不能覆盖新关键词。
            first.complete(listOf(result("stale")))
            runCurrent()
            assertTrue(viewModel.uiState.value.results.isEmpty())
            advanceUntilIdle()
            assertEquals(listOf("m-adios"), viewModel.uiState.value.results.map { it.id })
        }

    @Test
    fun clearingQueryCancelsPendingSearchAndResets() =
        runTest {
            val repository = RecordingRepository()
            val viewModel = vm(repository)
            viewModel.onQueryChange("ana")
            viewModel.onQueryChange("")
            advanceUntilIdle()
            assertTrue(repository.queries.isEmpty())
            assertEquals(V4GlobalSearchPhase.Idle, v4GlobalSearchPhase(viewModel.uiState.value))
        }

    @Test
    fun imeSearchSkipsDebounceAndDoesNotRepeatSameKeyword() =
        runTest {
            val repository = RecordingRepository()
            val viewModel = vm(repository)
            viewModel.onQueryChange("ana")
            viewModel.search()
            runCurrent()
            assertEquals(listOf("ana"), repository.queries)
            advanceUntilIdle()
            viewModel.search()
            advanceUntilIdle()
            assertEquals(listOf("ana"), repository.queries)
        }

    @Test
    fun noResultsAnywhereShowsSingleEmptyState() =
        runTest {
            val viewModel = vm(RecordingRepository())
            viewModel.onQueryChange("zzz")
            assertEquals(V4GlobalSearchPhase.Segments, v4GlobalSearchPhase(viewModel.uiState.value))
            assertEquals(V4GlobalSearchBody.Loading, v4GlobalSearchBody(viewModel.uiState.value, V4GlobalSearchSegment.Messages))
            advanceUntilIdle()
            assertEquals(V4GlobalSearchPhase.NoResults, v4GlobalSearchPhase(viewModel.uiState.value))
        }

    @Test
    fun segmentAutoFallsToFirstNonEmptyUntilUserPicks() =
        runTest {
            val viewModel = vm(RecordingRepository())
            viewModel.onQueryChange("jefe")
            advanceUntilIdle()
            assertEquals(V4GlobalSearchSegment.Contacts, v4GlobalSearchEffectiveSegment(viewModel.uiState.value))
            viewModel.selectSegment(V4GlobalSearchSegment.Chats)
            assertEquals(V4GlobalSearchSegment.Chats, v4GlobalSearchEffectiveSegment(viewModel.uiState.value))
            assertEquals(V4GlobalSearchBody.Empty, v4GlobalSearchBody(viewModel.uiState.value, V4GlobalSearchSegment.Chats))
            viewModel.onQueryChange("ana")
            assertNull(viewModel.uiState.value.segment)
            assertEquals(V4GlobalSearchSegment.Chats, v4GlobalSearchEffectiveSegment(viewModel.uiState.value))
        }

    @Test
    fun messageSearchFailureShowsRetryableError() =
        runTest {
            val viewModel = vm(FailingSearchRepository("搜索失败，请重试"))
            viewModel.onQueryChange("基座")
            advanceUntilIdle()
            val state = viewModel.uiState.value
            assertEquals("搜索失败，请重试", state.errorMessage)
            assertFalse(state.isSearching)
            viewModel.selectSegment(V4GlobalSearchSegment.Messages)
            assertEquals(V4GlobalSearchBody.Error, v4GlobalSearchBody(viewModel.uiState.value, V4GlobalSearchSegment.Messages))
        }

    @Test
    fun usernamesExcludeSelfDeletedAndPeopleAlreadyShown() =
        runTest {
            val viewModel =
                vm(
                    RecordingRepository(),
                    users = {
                        listOf(
                            Contact("me", "me", "Yo"),
                            Contact("u-ana", "ana2026", "Ana López"),
                            Contact("u-x", "anax", "Ana X", accountDeleted = true),
                            Contact("u-new", "ana_new", "Ana Nueva"),
                        )
                    },
                )
            viewModel.onQueryChange("@ana")
            advanceUntilIdle()
            assertEquals(listOf("u-new"), viewModel.uiState.value.usernames.map { it.contact.userId })
        }

    @Test
    fun shortKeywordDoesNotCallUserSearch() =
        runTest {
            var called = false
            val viewModel = vm(RecordingRepository(), users = { called = true; emptyList() })
            viewModel.onQueryChange("@a")
            advanceUntilIdle()
            assertFalse(called)
        }

    @Test
    fun trendingLoadsOnInitAndSuggestionOpensMessages() =
        runTest {
            val viewModel = vm(InMemoryChatRepository())
            advanceUntilIdle()
            assertEquals("RedCode", viewModel.uiState.value.trendingKeywords.first().keyword)
            viewModel.useSuggestion("迁移基座")
            advanceUntilIdle()
            assertEquals(V4GlobalSearchSegment.Messages, viewModel.uiState.value.segment)
            assertEquals("seed-1", viewModel.uiState.value.results.single().id)
        }

    @Test
    fun strings_presentInNineLocales() {
        assertLocalized(
            "strings_v4_011_t047.xml",
            listOf(
                "v4_011m_search_placeholder", "v4_011m_search_seg_chats", "v4_011m_search_seg_contacts", "v4_011m_search_seg_messages",
                "v4_011m_search_section_people", "v4_011m_search_section_usernames", "v4_011m_search_idle_title", "v4_011m_search_idle_text",
                "v4_011m_search_none_title", "v4_011m_search_none_text", "v4_011m_search_empty_chats", "v4_011m_search_empty_contacts",
                "v4_011m_search_empty_messages", "v4_011m_search_empty_text", "v4_011m_search_member_of",
            ),
        )
    }

    private fun result(id: String) =
        GlobalMessageSearchResult(id = id, roomId = "g1", roomName = "Grupo QA", senderId = "u", senderName = "U", content = id, messageType = "text", timestamp = now)

    /** 记录消息搜索请求；[gate] 里的关键词挂起到外部完成，用来模拟旧请求晚到。 */
    private inner class RecordingRepository(
        private val gate: Map<String, CompletableDeferred<List<GlobalMessageSearchResult>>> = emptyMap(),
    ) : ChatRepository by InMemoryChatRepository() {
        val queries = mutableListOf<String>()

        override suspend fun searchMessagesGlobal(query: String, roomId: String?, limit: Int): List<GlobalMessageSearchResult> {
            queries += query
            gate[query]?.let { return it.await() }
            return if (query == "zzz" || query == "jefe") emptyList() else listOf(result("m-$query"))
        }
    }

    private class FailingSearchRepository(
        private val failureMessage: String,
    ) : ChatRepository by InMemoryChatRepository() {
        override suspend fun searchMessagesGlobal(
            query: String,
            roomId: String?,
            limit: Int,
        ): List<GlobalMessageSearchResult> {
            throw IllegalStateException(failureMessage)
        }
    }
}
