package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.net.SocketTimeoutException
import java.util.UUID
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class MessageSendIdempotencyTest {
    @Test
    fun keyReusesUuidOfLocalPendingId() {
        val uuid = UUID.randomUUID().toString()
        assertEquals(uuid, MessageSendIdempotency.keyFor("local-$uuid"))
        assertEquals(uuid, MessageSendIdempotency.keyFor("local-${uuid.uppercase()}"))
    }

    @Test
    fun nonUuidIdsDeriveStableValidUuid() {
        val first = MessageSendIdempotency.keyFor("legacy-42")
        assertEquals(first, MessageSendIdempotency.keyFor("legacy-42"))
        assertEquals(first, UUID.fromString(first).toString())
        assertNotEquals(first, MessageSendIdempotency.keyFor("legacy-43"))
        val nil = MessageSendIdempotency.keyFor("local-00000000-0000-0000-0000-000000000000")
        assertNotEquals("00000000-0000-0000-0000-000000000000", nil)
    }

    @Test
    fun retryableClassification() {
        listOf(408, 429, 502, 503, 504).forEach { assertTrue("$it", MessageSendRetryPolicy.isRetryable(NetworkFailure(statusCode = it, message = "x"))) }
        listOf(400, 401, 403, 404, 409, 413, 422, 500).forEach { assertFalse("$it", MessageSendRetryPolicy.isRetryable(NetworkFailure(statusCode = it, message = "x"))) }
        assertTrue(MessageSendRetryPolicy.isRetryable(SocketTimeoutException("t")))
        assertTrue(MessageSendRetryPolicy.isRetryable(IOException("reset")))
        assertTrue(MessageSendRetryPolicy.isRetryable(NetworkFailure(message = "io", cause = IOException("x"))))
        assertFalse(MessageSendRetryPolicy.isRetryable(NetworkFailure(message = "parse")))
        assertFalse(MessageSendRetryPolicy.isRetryable(ClientUpgradeRequiredException(message = "upgrade")))
        assertFalse(MessageSendRetryPolicy.isRetryable(CancellationException("c")))
        assertFalse(MessageSendRetryPolicy.isRetryable(IllegalStateException("x")))
    }

    @Test
    fun runBacksOffExponentiallyAndStopsAtMaxAttempts() = runTest {
        val delays = mutableListOf<Long>()
        val policy = MessageSendRetryPolicy(maxAttempts = 4, initialDelayMs = 500, maxDelayMs = 1_500, delay = { delays += it })
        var calls = 0
        val error = runCatching {
            policy.run { calls += 1; throw NetworkFailure(statusCode = 504, message = "timeout") }
        }.exceptionOrNull()
        assertEquals(504, (error as NetworkFailure).statusCode)
        assertEquals(4, calls)
        assertEquals(listOf(500L, 1_000L, 1_500L), delays)
    }

    @Test
    fun runStopsOnNonRetryableAndHonoursBeforeAttempt() = runTest {
        var calls = 0
        var checks = 0
        val policy = MessageSendRetryPolicy(delay = {})
        val error = runCatching {
            policy.run(beforeAttempt = { checks += 1 }) { calls += 1; throw NetworkFailure(statusCode = 403, message = "no") }
        }.exceptionOrNull()
        assertEquals(403, (error as NetworkFailure).statusCode)
        assertEquals(1, calls)
        assertEquals(1, checks)

        var aborted = 0
        val abort = runCatching {
            policy.run(beforeAttempt = { if (aborted++ == 1) throw CancellationException("account changed") }) {
                throw IOException("reset")
            }
        }.exceptionOrNull()
        assertTrue(abort is CancellationException)
    }

    @Test
    fun requestBodyEncodesKeyOnlyWhenPresent() {
        val json = kotlinx.serialization.json.Json { ignoreUnknownKeys = true }
        assertEquals("""{"content":"hi"}""", json.encodeToString(SendTextMessageRequest.serializer(), SendTextMessageRequest(content = "hi")))
        assertEquals(
            """{"content":"hi","idempotency_key":"k"}""",
            json.encodeToString(SendTextMessageRequest.serializer(), SendTextMessageRequest(content = "hi", idempotencyKey = "k")),
        )
        assertTrue(json.encodeToString(SendRichMessageRequest.serializer(), SendRichMessageRequest(idempotencyKey = "k")).contains("\"idempotency_key\":\"k\""))
    }
}
