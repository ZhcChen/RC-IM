package com.redcode.im.androidapp.data.entitlements

import android.content.Context
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull

// 014 T026 / 019 FR-011：账号权益（`GET /users/me/entitlements` + WS `entitlements_update`）。
// 中文特供能力统一读服务端权益，不再按编译版本判断；没有缓存或读取失败时按未开通处理（fail closed）。

/** 发送前翻译档位（`msg.send_translation`）。 */
enum class SendTranslationTier(val wire: String) {
    Off("off"),
    Optional("optional"),
    Forced("forced"),
    ;

    companion object {
        fun fromWire(value: String?): SendTranslationTier = entries.firstOrNull { it.wire == value?.trim()?.lowercase() } ?: Off
    }
}

/** 当前账号的有效权益（只读 `entitlements` 一层）；默认值即未开通。 */
data class Entitlements(
    /** `msg.view_recalled`：撤回、为对方删除的消息保留原文。 */
    val viewRecalled: Boolean = false,
    /** `chat.peer_history_view`：对方清空 / 删除聊天 / 删好友不影响本侧，可读 peer-events。 */
    val peerHistoryView: Boolean = false,
    val sendTranslation: SendTranslationTier = SendTranslationTier.Off,
    /** `msg.send_translation.default_pair`：`source` → `target`。 */
    val sendTranslationDefaultPair: Pair<String, String>? = null,
    val receiveAutoTranslateDefault: Boolean = false,
    val translationZh: Boolean = false,
    /**
     * `contacts.request_conversion_stats`：**已废弃，客户端不读取**。2026-12-02 起好友申请处理时间与
     * 当日通过人数改为所有用户可用的普通功能（011 T038），只为兼容服务端返回保留解析。
     */
    val requestConversionStats: Boolean = false,
    /** 最早的到期时间：到点重新拉取。 */
    val nextChangeAt: Instant? = null,
    val version: String? = null,
    /** 当前有效套餐代码。 */
    val planCodes: List<String> = emptyList(),
    /** 023 FR-009 / FR-012：当前有效套餐（“我的订阅”页显示名称与到期时间）。 */
    val plans: List<SubscribedPlan> = emptyList(),
) {
    /** 是否开通了任何一项“保留原文”能力（为对方删除的原文对两项任一开通者可见）。 */
    val retainsDeletedContent: Boolean get() = viewRecalled || peerHistoryView

    /**
     * 自动翻译设置页（019 FR-030，中文特供能力）是否显示：开通了接收自动翻译默认、中文翻译或发送翻译任一项。
     */
    val showsAutoTranslateSettings: Boolean
        get() = receiveAutoTranslateDefault || translationZh || sendTranslation != SendTranslationTier.Off

    /** 019 T045：任一“保留原文”能力未开通——本地需要（幂等）擦除不允许保留的原文。 */
    val needsRetentionEnforcement: Boolean get() = !viewRecalled || !peerHistoryView

    /** 019 T045：`next_change_at` 已到（离线跨过到期时间时，这份权益不能再沿用）。 */
    fun isExpiredAt(at: Instant): Boolean = nextChangeAt?.let { !at.isBefore(it) } == true

    companion object {
        val None = Entitlements()
    }
}

/** `GET /users/me/entitlements` 的 `plans[]` 一项；[expiresAt] 为 null 表示长期。 */
data class SubscribedPlan(
    val code: String,
    val name: String,
    val startsAt: Instant? = null,
    val expiresAt: Instant? = null,
) {
    val permanent: Boolean get() = expiresAt == null
}

object EntitlementsJson {
    private val json = Json { ignoreUnknownKeys = true }

    /** 宽松解码 `GET /users/me/entitlements` 的响应（或 WS 事件的 `data`）；不认识的值按默认。 */
    fun parse(element: JsonElement?): Entitlements {
        val obj = element as? JsonObject ?: return Entitlements.None
        val values = obj["entitlements"] as? JsonObject ?: JsonObject(emptyMap())
        val pair =
            (values["msg.send_translation.default_pair"] as? JsonObject)?.let { p ->
                val source = p.string("source")
                val target = p.string("target")
                if (source != null && target != null && source != target) source to target else null
            }
        return Entitlements(
            viewRecalled = values.bool("msg.view_recalled"),
            peerHistoryView = values.bool("chat.peer_history_view"),
            sendTranslation = SendTranslationTier.fromWire(values.string("msg.send_translation")),
            sendTranslationDefaultPair = pair,
            receiveAutoTranslateDefault = values.bool("msg.receive_auto_translate_default"),
            translationZh = values.bool("i18n.translation_zh"),
            requestConversionStats = values.bool("contacts.request_conversion_stats"),
            nextChangeAt = obj.instant("next_change_at"),
            version = obj.string("version"),
            planCodes =
                (obj["plans"] as? kotlinx.serialization.json.JsonArray)
                    ?.mapNotNull { (it as? JsonObject)?.string("code") }
                    .orEmpty(),
            plans =
                (obj["plans"] as? kotlinx.serialization.json.JsonArray)
                    ?.mapNotNull { item ->
                        val plan = item as? JsonObject ?: return@mapNotNull null
                        val code = plan.string("code") ?: return@mapNotNull null
                        SubscribedPlan(
                            code = code,
                            name = plan.string("name") ?: code,
                            startsAt = plan.instant("starts_at"),
                            expiresAt = plan.instant("expires_at"),
                        )
                    }.orEmpty(),
        )
    }

    fun parse(text: String?): Entitlements =
        text?.takeIf { it.isNotBlank() }?.let { raw -> runCatching { parse(json.parseToJsonElement(raw)) }.getOrNull() } ?: Entitlements.None

    /** WS `entitlements_update`：`data` 与 GET 响应同形（protobuf 的 `data_json` 由解码器还原为 `data`）。 */
    fun fromEvent(payload: JsonObject): Entitlements? {
        val data = payload["data"] as? JsonObject ?: return null
        return parse(data)
    }

    private fun JsonObject.string(key: String): String? =
        (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull?.trim()?.takeIf(String::isNotEmpty)

    private fun JsonObject.bool(key: String): Boolean = (this[key] as? JsonPrimitive)?.booleanOrNull == true

    private fun JsonObject.instant(key: String): Instant? {
        val raw = string(key) ?: return null
        return runCatching { Instant.parse(raw) }.recoverCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull()
    }
}

/** 按账号缓存最后一次权益响应（原始 JSON）。 */
interface EntitlementsCacheStore {
    fun load(userId: String): String?

    fun save(userId: String, json: String)

    fun clear(userId: String)
}

class InMemoryEntitlementsCacheStore : EntitlementsCacheStore {
    private val values = HashMap<String, String>()

    @Synchronized override fun load(userId: String): String? = values[userId]

    @Synchronized override fun save(userId: String, json: String) {
        values[userId] = json
    }

    @Synchronized override fun clear(userId: String) {
        values.remove(userId)
    }
}

class SharedPreferencesEntitlementsCacheStore(context: Context) : EntitlementsCacheStore {
    private val prefs = context.applicationContext.getSharedPreferences("redcode_entitlements", Context.MODE_PRIVATE)

    override fun load(userId: String): String? = prefs.getString(key(userId), null)

    override fun save(userId: String, json: String) {
        prefs.edit().putString(key(userId), json).apply()
    }

    override fun clear(userId: String) {
        prefs.edit().remove(key(userId)).apply()
    }

    private fun key(userId: String) = "entitlements:$userId"
}

interface EntitlementsRemote {
    /** 返回原始 JSON；未登录 / 失败抛异常。 */
    suspend fun fetch(): JsonElement
}

class HttpEntitlementsRemote(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : EntitlementsRemote {
    override suspend fun fetch(): JsonElement {
        val token =
            session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
                ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")
        return apiClient.get<JsonElement>(APIEndpoint(HTTPMethod.GET, "/users/me/entitlements"), bearerToken = token)
    }
}

/**
 * 权益仓库：登录、WS 重连、回到前台、收到 `entitlements_update`、到达 `next_change_at` 时刷新。
 * 状态同时写到进程级 [AccountEntitlements]，供聊天渲染、实时缓存等无法注入依赖的位置读取。
 *
 * 019 FR-012 / T045：只要当前有任一“保留原文”能力未开通，每次采用权益（含冷启动读缓存）都调用 [enforceRetention]
 * 幂等擦除本地不允许保留的原文；不再只在“开通 → 未开通”那一刻触发一次（中途被杀会漏擦）。擦除失败记日志并按
 * [retryDelaysMillis] 退避重试，下次采用权益时也会再擦。
 * 缓存或当前值的 `next_change_at` 已过而又刷新不到（离线）时按未开通处理（fail closed）。
 */
class EntitlementsRepository(
    private val remote: EntitlementsRemote?,
    private val cache: EntitlementsCacheStore,
    private val currentUserId: () -> String?,
    private val scope: CoroutineScope,
    /** 参数：当前权益；是否比上一次采用的权益收窄（收窄时调用方另行刷新会话列表末条预览）。 */
    private val enforceRetention: suspend (Entitlements, Boolean) -> Unit = { _, _ -> },
    private val now: () -> Instant = Instant::now,
    private val logFailure: (String, Throwable) -> Unit = { message, error ->
        com.redcode.im.androidapp.core.logging.AppLog.w("entitlements", message, error)
    },
    private val retryDelaysMillis: List<Long> = listOf(2_000L, 15_000L, 60_000L),
) {
    private val mutex = Mutex()
    private val mutable = MutableStateFlow(Entitlements.None)
    val state: StateFlow<Entitlements> = mutable.asStateFlow()
    private var expiryJob: Job? = null
    private var retryJob: Job? = null
    private var loadedUserId: String? = null

    /** 登录后先用本账号缓存（不等网络），再联网刷新。缓存已越过 `next_change_at` 时不采用（按未开通，等联网刷新）。 */
    suspend fun restoreCached() {
        val userId = currentUserId() ?: return
        if (loadedUserId == userId) return
        val cached = cache.load(userId)?.let(EntitlementsJson::parse) ?: Entitlements.None
        loadedUserId = userId
        apply(if (cached.isExpiredAt(now())) Entitlements.None else cached)
    }

    suspend fun refresh() {
        val remote = remote ?: return
        val userId = currentUserId() ?: return
        mutex.withLock {
            try {
                val raw = remote.fetch()
                cache.save(userId, raw.toString())
                loadedUserId = userId
                apply(EntitlementsJson.parse(raw))
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                // 401/403：按未开通处理；其它（断网、超时）保留当前状态，下次触发再试——但当前值已越过
                // `next_change_at`（离线跨过到期时间）时不再沿用，按未开通处理（T045）。
                if (error is NetworkFailure && (error.statusCode == 401 || error.statusCode == 403)) {
                    apply(Entitlements.None)
                } else if (mutable.value.isExpiredAt(now())) {
                    apply(Entitlements.None)
                }
            }
        }
    }

    /** WS `entitlements_update`：直接采用事件携带的权益，并写缓存。 */
    suspend fun applyEvent(payload: JsonObject) {
        val userId = currentUserId() ?: return
        val data = payload["data"] as? JsonObject
        if (data == null) {
            refresh()
            return
        }
        cache.save(userId, data.toString())
        apply(EntitlementsJson.parse(data))
    }

    /** 退出登录：清空状态（不触发擦除，本地库由登出流程整体清空）。 */
    fun clear() {
        expiryJob?.cancel()
        retryJob?.cancel()
        currentUserId()?.let(cache::clear)
        loadedUserId = null
        mutable.value = Entitlements.None
        AccountEntitlements.update(Entitlements.None)
    }

    private suspend fun apply(value: Entitlements) {
        val previous = mutable.value
        mutable.value = value
        AccountEntitlements.update(value)
        scheduleExpiry(value.nextChangeAt)
        val narrowed = (previous.viewRecalled && !value.viewRecalled) || (previous.peerHistoryView && !value.peerHistoryView)
        if (value.needsRetentionEnforcement) enforceNow(value, narrowed)
    }

    /** 擦除一次；失败（例如本地库忙、磁盘错误）记日志并退避重试，不静默吞掉。 */
    private suspend fun enforceNow(value: Entitlements, narrowed: Boolean) {
        retryJob?.cancel()
        try {
            enforceRetention(value, narrowed)
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            logFailure("retention wipe failed attempt=1", error)
            scheduleRetry(attempt = 0, narrowed = narrowed)
        }
    }

    private fun scheduleRetry(attempt: Int, narrowed: Boolean) {
        val wait = retryDelaysMillis.getOrNull(attempt) ?: return
        retryJob =
            scope.launch {
                delay(wait)
                val current = mutable.value
                if (!current.needsRetentionEnforcement) return@launch
                try {
                    enforceRetention(current, narrowed)
                } catch (cancelled: CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    logFailure("retention wipe failed attempt=${attempt + 2}", error)
                    scheduleRetry(attempt + 1, narrowed)
                }
            }
    }

    private fun scheduleExpiry(at: Instant?) {
        expiryJob?.cancel()
        if (at == null) return
        val waitMillis = (at.toEpochMilli() - now().toEpochMilli()).coerceAtLeast(0L) + EXPIRY_GRACE_MILLIS
        expiryJob =
            scope.launch {
                delay(waitMillis)
                // 已在执行：后续 apply 重新排期时不要取消自己。
                expiryJob = null
                refresh()
                // 刷新不到（离线）时 refresh 已按到期处理；这里兜底（无远端时同样失效）。
                if (mutable.value.isExpiredAt(now())) apply(Entitlements.None)
            }
    }

    private companion object {
        const val EXPIRY_GRACE_MILLIS = 1_000L
    }
}

/** 进程级当前账号权益（聊天渲染与实时缓存读取）；由 [EntitlementsRepository] 更新。 */
object AccountEntitlements {
    private val mutable = MutableStateFlow(Entitlements.None)
    val flow: StateFlow<Entitlements> = mutable.asStateFlow()
    val current: Entitlements get() = mutable.value

    fun update(value: Entitlements) {
        mutable.value = value
    }
}
