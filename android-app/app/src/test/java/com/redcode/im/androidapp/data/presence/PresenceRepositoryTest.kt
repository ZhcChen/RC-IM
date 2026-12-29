package com.redcode.im.androidapp.data.presence

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.time.Instant
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class PresenceRepositoryTest {
    private val session =
        MutableStateFlow<AuthSession?>(AuthSession(AuthUser("me", "me", "Me"), TokenPair("access-token", "refresh-token")))

    @Test
    fun refresh_dedupesBatchesAndMapsResults() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)
            val ids = (1..450).map { "u$it" }

            repository.refresh(ids + ids.take(10) + listOf(" ", ""))

            assertEquals(listOf(200, 200, 50), remote.calls.map { it.size })
            assertEquals(450, remote.calls.flatten().toSet().size)
            assertEquals(setOf("access-token"), remote.tokens.toSet())
            assertEquals(450, repository.presence.value.size)
            assertEquals(true, repository.presence.value["u2"]?.online)
            assertEquals(Instant.parse("2026-11-15T08:00:00Z"), repository.presence.value["u1"]?.lastSeenAt)
        }

    @Test
    fun refresh_omittedIdsBecomeUnknownAndFreshIdsAreSkipped() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)

            repository.refresh(listOf("a", "b"))
            assertEquals(setOf("a", "b"), repository.presence.value.keys)

            // 5 秒内重复查询不发请求
            repository.refresh(listOf("a", "b"))
            assertEquals(1, remote.calls.size)

            advanceTimeBy(5_000)
            remote.hidden += "b"
            repository.refresh(listOf("a", "b"))
            assertEquals(2, remote.calls.size)
            assertEquals(setOf("a"), repository.presence.value.keys)
        }

    @Test
    fun refresh_notFoundDisablesSilentlyAndOtherFailuresKeepCache() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)
            repository.refresh(listOf("a"))

            advanceTimeBy(10_000)
            remote.failure = IOException("offline")
            repository.refresh(listOf("a"))
            assertEquals(setOf("a"), repository.presence.value.keys)
            assertFalse(repository.disabled.value)

            remote.failure = NetworkFailure(statusCode = 404, message = "Not Found")
            repository.refresh(listOf("a"))
            assertTrue(repository.disabled.value)

            val callsAfterDisable = remote.calls.size
            remote.failure = null
            advanceTimeBy(10_000)
            repository.refresh(listOf("a"))
            assertEquals(callsAfterDisable, remote.calls.size)
        }

    @Test
    fun poll_queriesImmediatelyThenOnIntervalAndStopsWhenCancelled() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)

            val job = launch { repository.poll(flowOf(listOf("peer")), 30_000) }
            runCurrent()
            assertEquals(1, remote.calls.size)
            advanceTimeBy(29_999)
            runCurrent()
            assertEquals(1, remote.calls.size)
            advanceTimeBy(1)
            runCurrent()
            assertEquals(2, remote.calls.size)

            job.cancel()
            advanceTimeBy(120_000)
            runCurrent()
            assertEquals(2, remote.calls.size)
        }

    @Test
    fun poll_pausesInBackgroundAndResumesImmediatelyInForeground() =
        runTest {
            val remote = FakePresenceRemote()
            val foreground = MutableStateFlow(true)
            val repository = repository(remote, foreground)

            val job = launch { repository.poll(flowOf(listOf("a", "b", "a")), 60_000) }
            runCurrent()
            assertEquals(listOf(listOf("a", "b")), remote.calls)

            foreground.value = false
            advanceTimeBy(180_000)
            runCurrent()
            assertEquals(1, remote.calls.size)

            foreground.value = true
            runCurrent()
            assertEquals(2, remote.calls.size)
            job.cancel()
        }

    @Test
    fun poll_stopsAfterNotFound() =
        runTest {
            val remote = FakePresenceRemote().apply { failure = NetworkFailure(statusCode = 404, message = "Not Found") }
            val repository = repository(remote)

            val job = launch { repository.poll(flowOf(listOf("a")), 30_000) }
            runCurrent()
            advanceTimeBy(300_000)
            runCurrent()

            assertEquals(1, remote.calls.size)
            assertTrue(repository.disabled.value)
            job.cancel()
        }

    @Test
    fun poll_targetChangeRequeriesNewIds() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)
            val targets = MutableStateFlow<Collection<String>>(listOf("a"))

            val job = launch { repository.poll(targets, 60_000) }
            runCurrent()
            advanceTimeBy(10_000)
            targets.value = listOf("a", "b")
            runCurrent()

            assertEquals(listOf(listOf("a"), listOf("a", "b")), remote.calls)
            job.cancel()
        }

    @Test
    fun accountChangeAndClear_dropCache() =
        runTest {
            val remote = FakePresenceRemote()
            val repository = repository(remote)
            repository.refresh(listOf("a"))

            session.value = AuthSession(AuthUser("other", "other", "Other"), TokenPair("token-2", "refresh-2"))
            remote.hidden += "a"
            repository.refresh(listOf("b"))
            assertEquals(setOf("b"), repository.presence.value.keys)
            assertEquals("token-2", remote.tokens.last())

            repository.clear()
            assertTrue(repository.presence.value.isEmpty())

            session.value = null
            repository.refresh(listOf("c"))
            assertEquals(2, remote.calls.size)
        }

    private fun TestScope.repository(
        remote: FakePresenceRemote,
        foreground: MutableStateFlow<Boolean> = MutableStateFlow(true),
    ): PresenceRepository =
        PresenceRepository(
            remoteDataSource = remote,
            session = session,
            appForeground = foreground,
            nowMillis = { testScheduler.currentTime },
        )
}

private class FakePresenceRemote : PresenceRemoteDataSource {
    val calls = mutableListOf<List<String>>()
    val tokens = mutableListOf<String>()
    val hidden = mutableSetOf<String>()
    var failure: Exception? = null

    override suspend fun query(token: String, userIds: List<String>): List<UserPresenceDTO> {
        calls += userIds
        tokens += token
        failure?.let { throw it }
        return userIds.filterNot { it in hidden }.mapIndexed { index, id ->
            UserPresenceDTO(
                userId = id,
                online = index % 2 == 1,
                lastSeenAt = if (index % 2 == 1) null else "2026-11-15T16:00:00+08:00",
            )
        }
    }
}
