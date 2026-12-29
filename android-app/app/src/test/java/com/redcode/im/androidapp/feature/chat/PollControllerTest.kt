package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.data.polls.*
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.*
import kotlinx.coroutines.ExperimentalCoroutinesApi
import org.junit.Assert.*
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class PollControllerTest {
    private fun snapshot(closed: Boolean = false) = PollSnapshot(PollInfo("p", "r", "owner", "Question", false, if (closed) "now" else null), listOf(PollOption("a", "A", 0, 1), PollOption("b", "B", 1, 0)), listOf("a"))
    private class Repo(var value: PollSnapshot) : PollRepository {
        override val revision = MutableStateFlow(0L)
        var calls = 0
        var votes = 0
        var failure = false
        var wait: CompletableDeferred<Unit>? = null
        override fun invalidate() { revision.value++ }
        override suspend fun get(id: String): PollSnapshot { calls++; if (failure) error("offline"); return value }
        override suspend fun create(roomId: String, question: String, options: List<String>, multiple: Boolean) = value
        override suspend fun vote(id: String, options: List<String>) { votes++; wait?.await(); if (failure) error("offline"); value = value.copy(myOptionIds = options) }
        override suspend fun clear(id: String) { value = value.copy(myOptionIds = emptyList()) }
        override suspend fun close(id: String) { value = value.copy(poll = value.poll.copy(closedAt = "now")) }
    }
    @Test fun restoresSelectionRefreshesRealtimeAndDisablesClosedPoll() = runTest {
        val repo = Repo(snapshot())
        val controller = PollController(this, repo, "p", "r")
        runCurrent()
        assertEquals(setOf("a"), controller.state.value.selected)
        repo.value = snapshot(true); repo.invalidate(); runCurrent()
        controller.toggle("b"); controller.act("vote"); runCurrent()
        assertEquals(setOf("a"), controller.state.value.selected)
        assertEquals(0, repo.votes)
        assertEquals(2, repo.calls)
        controller.close()
    }
    @Test fun requestLocksSelectionAndPreventsDuplicateVoteThenRestoresAfterFailure() = runTest {
        val repo = Repo(snapshot()).apply { wait = CompletableDeferred() }
        val controller = PollController(this, repo, "p", "r")
        runCurrent(); controller.toggle("b"); controller.act("vote"); runCurrent()
        controller.toggle("a"); controller.act("vote")
        assertEquals(setOf("b"), controller.state.value.selected)
        assertEquals(1, repo.votes)
        repo.failure = true; repo.wait!!.complete(Unit); runCurrent()
        assertTrue(controller.state.value.failed)
        assertFalse(controller.state.value.saving)
        assertNotNull(controller.state.value.snapshot)
        assertEquals(setOf("b"), controller.state.value.selected)
        repo.failure = false; controller.act("vote"); runCurrent()
        assertFalse(controller.state.value.failed)
        assertEquals(listOf("b"), repo.value.myOptionIds)
        controller.act("clear"); runCurrent()
        assertTrue(controller.state.value.selected.isEmpty())
        controller.close()
    }
    @Test fun wrongRoomResponseIsRejectedAndCloseStopsReloads() = runTest {
        val repo = Repo(snapshot().copy(poll = snapshot().poll.copy(roomId = "other")))
        val controller = PollController(this, repo, "p", "r")
        runCurrent()
        assertTrue(controller.state.value.failed)
        assertNull(controller.state.value.snapshot)
        controller.close(); repo.invalidate(); runCurrent()
        assertEquals(1, repo.calls)
    }
    @Test fun remoteVoteRefreshKeepsUnsubmittedSelection() = runTest {
        val repo = Repo(snapshot())
        val controller = PollController(this, repo, "p", "r")
        runCurrent(); controller.toggle("b")
        repo.invalidate(); runCurrent()
        assertEquals(setOf("b"), controller.state.value.selected)
        controller.act("clear"); runCurrent()
        assertTrue(controller.state.value.selected.isEmpty())
        controller.close()
    }
    @Test fun lateResponseCannotReplaceNewerSnapshot() = runTest {
        val old = CompletableDeferred<PollSnapshot>()
        val fresh = snapshot().copy(poll = snapshot().poll.copy(question = "fresh"))
        var calls = 0
        val delegate = Repo(snapshot())
        val repo = object : PollRepository by delegate {
            override suspend fun get(id: String): PollSnapshot = if (++calls == 1) old.await() else fresh
        }
        val controller = PollController(this, repo, "p", "r")
        runCurrent()
        controller.refresh()
        old.complete(snapshot())
        runCurrent()
        assertEquals("fresh", controller.state.value.snapshot?.poll?.question)
        controller.close()
    }
    @Test fun validatesUnicodeAndOptionBounds() {
        assertTrue(validPollDraft("😀".repeat(500), listOf("A", "B")))
        assertFalse(validPollDraft("😀".repeat(501), listOf("A", "B")))
        assertFalse(validPollDraft("Q", listOf("A")))
        assertFalse(validPollDraft("Q", List(13) { "A" }))
        assertFalse(validPollDraft("Q", listOf("  ", "B")))
        assertFalse(validPollDraft("Q", listOf("A".repeat(201), "B")))
    }
}
