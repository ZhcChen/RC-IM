package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import com.redcode.im.androidapp.network.NetworkFailure
import java.io.IOException
import java.util.UUID
import kotlinx.coroutines.CancellationException

/**
 * 明文发消息幂等键（016 P4，`POST /rooms/:room_id/messages` 的 `idempotency_key`）。
 *
 * 键由本地待发消息 ID 确定性得出：`local-<uuid>` 直接取其中的 UUID，其它写法按名字派生 UUID。
 * 待发消息 ID 本身随本地消息记录持久化（Room），所以同一条消息的自动重试、失败后手动重发、
 * App 重启后恢复的待发记录都会得到同一个键，服务端据此只落库一条并返回首次的消息。
 */
object MessageSendIdempotency {
    private const val LOCAL_PREFIX = "local-"
    private val NIL_UUID = UUID(0L, 0L)

    fun keyFor(localMessageId: String): String {
        val candidate = localMessageId.removePrefix(LOCAL_PREFIX)
        val parsed = runCatching { UUID.fromString(candidate) }.getOrNull()
            ?.takeIf { it != NIL_UUID && it.toString().equals(candidate, ignoreCase = true) }
        return (parsed ?: UUID.nameUUIDFromBytes("redcode-im-send:$localMessageId".encodeToByteArray())).toString()
    }
}

/**
 * 单次发送内的自动重试：只对“不知道是否已落库”的失败重试——网络/超时类 [IOException]、
 * HTTP 408/429/502/503/504；其它 4xx、业务错误、解析失败与取消不重试。重试全程复用同一幂等键，
 * 所以服务端已落库时返回首次消息、不会重复。退避为指数增长并有上限。
 */
class MessageSendRetryPolicy(
    val maxAttempts: Int = 3,
    private val initialDelayMs: Long = 500L,
    private val maxDelayMs: Long = 4_000L,
    private val delay: suspend (Long) -> Unit = { kotlinx.coroutines.delay(it) },
) {
    init {
        require(maxAttempts >= 1) { "maxAttempts must be >= 1" }
    }

    suspend fun <T> run(beforeAttempt: suspend () -> Unit = {}, block: suspend () -> T): T {
        var attempt = 1
        var backoff = initialDelayMs
        while (true) {
            beforeAttempt()
            try {
                return block()
            } catch (error: Throwable) {
                if (attempt >= maxAttempts || !isRetryable(error)) throw error
            }
            delay(backoff.coerceAtMost(maxDelayMs))
            backoff = (backoff * 2).coerceAtMost(maxDelayMs)
            attempt += 1
        }
    }

    companion object {
        val Default = MessageSendRetryPolicy()
        val NoRetry = MessageSendRetryPolicy(maxAttempts = 1)
        private val RETRYABLE_STATUS = setOf(408, 429, 502, 503, 504)

        fun isRetryable(error: Throwable): Boolean =
            when (error) {
                is CancellationException -> false
                is ClientUpgradeRequiredException -> false
                is NetworkFailure ->
                    error.statusCode?.let { it in RETRYABLE_STATUS }
                        ?: (error.cause is IOException)
                is IOException -> true
                else -> false
            }
    }
}
