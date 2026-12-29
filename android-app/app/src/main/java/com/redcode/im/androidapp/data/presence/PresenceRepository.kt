package com.redcode.im.androidapp.data.presence

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

data class UserPresence(
    val userId: String,
    val online: Boolean,
    val lastSeenAt: Instant?,
    /** 对方隐藏最后在线时间时服务端给的模糊档位；见 [LastSeenBucket]。 */
    val lastSeenBucket: LastSeenBucket? = null,
)

/** 隐藏最后在线时间时的模糊档位（011 FR-024，服务端 `last_seen_bucket`）。未知取值视为缺字段。 */
enum class LastSeenBucket(val wire: String) {
    Recently("recently"),
    WithinWeek("within_week"),
    WithinMonth("within_month"),
    LongAgo("long_ago"),
    ;

    companion object {
        fun fromWire(value: String?): LastSeenBucket? = entries.firstOrNull { it.wire == value?.trim() }
    }
}

/**
 * 在线状态缓存与轮询（进程内存，不落盘）。
 *
 * - [presence] 只包含服务端返回过的用户；无权查看（结果中缺席）的 id 视为未知并从缓存移除。
 * - 同一用户在 [freshnessMillis] 内已查询过则跳过，多个轮询方（会话列表 + 私聊页）不会重复请求；
 *   请求串行执行，批量去重后按 [MAX_BATCH] 分批。
 * - 接口 404（旧服务端）后本进程静默停用，不再轮询。
 * - 轮询只在 App 前台进行（[appForeground]），切回前台立即补查一次。
 */
class PresenceRepository(
    private val remoteDataSource: PresenceRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val appForeground: StateFlow<Boolean>,
    private val nowMillis: () -> Long = System::currentTimeMillis,
    private val freshnessMillis: Long = DEFAULT_FRESHNESS_MILLIS,
) {
    private val state = MutableStateFlow<Map<String, UserPresence>>(emptyMap())
    private val disabledState = MutableStateFlow(false)
    private val mutex = Mutex()
    private val fetchedAt = mutableMapOf<String, Long>()
    private var cacheOwner: String? = null

    val presence: StateFlow<Map<String, UserPresence>> = state.asStateFlow()

    /** 服务端不支持（404）后为 true，界面不再显示也不再轮询。 */
    val disabled: StateFlow<Boolean> = disabledState.asStateFlow()

    suspend fun refresh(userIds: Collection<String>) {
        if (disabledState.value) return
        val currentSession = session.value ?: return
        val token = currentSession.tokens.accessToken.takeIf { it.isNotBlank() } ?: return
        mutex.withLock {
            if (cacheOwner != currentSession.user.id) {
                cacheOwner = currentSession.user.id
                fetchedAt.clear()
                state.value = emptyMap()
            }
            val now = nowMillis()
            val targets =
                userIds
                    .map(String::trim)
                    .filter(String::isNotBlank)
                    .distinct()
                    .filter { id -> fetchedAt[id]?.let { now - it >= freshnessMillis } ?: true }
            for (batch in targets.chunked(MAX_BATCH)) {
                if (disabledState.value) return
                val result =
                    try {
                        remoteDataSource.query(token, batch)
                    } catch (error: CancellationException) {
                        throw error
                    } catch (error: NetworkFailure) {
                        if (error.statusCode == 404) disabledState.value = true
                        return
                    } catch (_: Exception) {
                        // 网络失败保留旧缓存，下一轮再试。
                        return
                    }
                val returned =
                    result
                        .filter { it.userId in batch }
                        .associate { dto ->
                            dto.userId to
                                UserPresence(dto.userId, dto.online, parseInstant(dto.lastSeenAt), LastSeenBucket.fromWire(dto.lastSeenBucket))
                        }
                val fetchedTime = nowMillis()
                batch.forEach { fetchedAt[it] = fetchedTime }
                state.value = state.value - batch.toSet() + returned
            }
        }
    }

    /**
     * 在调用方协程内持续轮询 [userIds]（目标集合变化时立即重查），App 后台或服务端停用时暂停。
     * 调用方离开页面时取消协程即停止。
     */
    suspend fun poll(userIds: Flow<Collection<String>>, intervalMillis: Long) {
        combine(
            userIds.map { ids -> ids.map(String::trim).filter(String::isNotBlank).toSet() }.distinctUntilChanged(),
            appForeground,
            disabledState,
        ) { ids, foreground, disabled -> if (foreground && !disabled) ids else emptySet() }
            .distinctUntilChanged()
            .collectLatest { ids ->
                if (ids.isEmpty()) return@collectLatest
                while (true) {
                    refresh(ids)
                    delay(intervalMillis)
                }
            }
    }

    suspend fun clear() {
        mutex.withLock {
            fetchedAt.clear()
            cacheOwner = null
            state.value = emptyMap()
        }
    }

    private fun parseInstant(value: String?): Instant? =
        value?.takeIf { it.isNotBlank() }?.let { raw ->
            runCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull()
                ?: runCatching { Instant.parse(raw) }.getOrNull()
        }

    companion object {
        const val MAX_BATCH = 200
        const val DIRECT_CHAT_INTERVAL_MILLIS = 30_000L
        const val LIST_INTERVAL_MILLIS = 60_000L
        private const val DEFAULT_FRESHNESS_MILLIS = 5_000L
    }
}
