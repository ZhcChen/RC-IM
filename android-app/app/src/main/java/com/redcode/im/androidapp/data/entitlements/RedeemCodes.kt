package com.redcode.im.androidapp.data.entitlements

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkErrorKind
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.networkErrorPresentation
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull

// 023 兑换码（T005 Android）：`POST /api/redeem-codes/redeem`，合同见 specs/023-redeem-codes/plan.md“接口合同”。

/** 兑换码输入规范化（与服务端一致）。 */
object RedeemCodeFormat {
    /** 生成码 16 位、自定义码最长 32 位：输入框按此截断，超出的部分不再接受。 */
    const val MAX_LENGTH = 32

    /** 原文上限（服务端超过 128 字符返回 42201）。 */
    const val MAX_RAW_LENGTH = 128

    /** 显示分组长度（`XXXX-XXXX-XXXX-XXXX`）。 */
    const val GROUP = 4

    /**
     * 与服务端 `normalize_code` 一致：全角转半角（U+FF01–U+FF5E，U+3000 视为空白）、去掉全部空白与分隔符
     * （`-`、`_`、U+2010–U+2015、U+2212、长音符 U+30FC / U+FF70、零宽 U+200B–U+200D / U+2060 / U+FEFF）、ASCII 转大写。
     */
    fun normalize(raw: String): String =
        buildString {
            raw.forEach { original ->
                val ch =
                    when (original) {
                        in '\uFF01'..'\uFF5E' -> original - 0xFEE0
                        '\u3000' -> ' '
                        else -> original
                    }
                if (ch.isWhitespace() || isSeparator(ch)) return@forEach
                append(if (ch in 'a'..'z') ch.uppercaseChar() else ch)
            }
        }

    private fun isSeparator(ch: Char): Boolean =
        ch == '-' || ch == '_' || ch in '\u2010'..'\u2015' || ch == '\u2212' || ch == '\u30FC' || ch == '\uFF70' ||
            ch in '\u200B'..'\u200D' || ch == '\u2060' || ch == '\uFEFF'

    /** 输入框接收的值：规范化后截到 [MAX_LENGTH]。 */
    fun normalizeInput(raw: String): String = normalize(raw).take(MAX_LENGTH)

    /** 按 4 位分组显示：`ABCDEFGH` → `ABCD-EFGH`。 */
    fun display(normalized: String): String = normalized.chunked(GROUP).joinToString("-")

    /** 分组显示时，规范化串中第 [offset] 个字符之前插入了多少个 `-`（光标映射用）。 */
    fun displayOffset(offset: Int, length: Int): Int {
        if (offset <= 0) return 0
        val clamped = offset.coerceAtMost(length)
        return clamped + (clamped - 1) / GROUP
    }

    /** [displayOffset] 的反向映射。 */
    fun normalizedOffset(displayOffset: Int, length: Int): Int {
        if (displayOffset <= 0) return 0
        val total = display("x".repeat(length)).length
        val clamped = displayOffset.coerceAtMost(total)
        return (clamped - clamped / (GROUP + 1)).coerceIn(0, length)
    }
}

@Serializable
data class RedeemCodeRequest(val code: String)

/** 兑换成功结果（合同 200 响应）。[expiresAt] 为 null 且 [permanent] 为 true 表示兑换后长期。 */
data class RedeemResult(
    val rewardType: String,
    val planCode: String?,
    val planName: String?,
    /** null 表示长期码。 */
    val durationDays: Int?,
    val expiresAt: Instant?,
    val permanent: Boolean,
    val extended: Boolean,
)

object RedeemResultJson {
    private val json = Json { ignoreUnknownKeys = true }

    /** 宽松解析；兼容项目响应信封（`{"data": {...}}`）与直接返回对象两种形态。 */
    fun parse(element: JsonElement): RedeemResult {
        val root = element as? JsonObject ?: throw IllegalArgumentException("redeem response is not an object")
        val obj =
            if (root["reward_type"] == null && root["data"] is JsonObject) root["data"] as JsonObject else root
        val plan = obj["plan"] as? JsonObject
        val expiresAt = obj.instant("expires_at")
        val permanent = (obj["permanent"] as? JsonPrimitive)?.booleanOrNull ?: (expiresAt == null)
        return RedeemResult(
            rewardType = obj.string("reward_type") ?: "subscription_plan",
            planCode = plan?.string("code"),
            planName = plan?.string("name"),
            durationDays = (obj["duration_days"] as? JsonPrimitive)?.takeIf { !it.isString }?.intOrNull,
            expiresAt = if (permanent) null else expiresAt,
            permanent = permanent,
            extended = (obj["extended"] as? JsonPrimitive)?.booleanOrNull == true,
        )
    }

    fun parse(text: String): RedeemResult = parse(json.parseToJsonElement(text))
}

/** 兑换失败原因（合同错误码 + 客户端侧的接口缺失 / 网络 / 服务端错误）。 */
sealed interface RedeemError {
    data object NotFound : RedeemError // 40430

    data class NotStarted(val startsAt: Instant?) : RedeemError // 40930

    data object AlreadyRedeemed : RedeemError // 40931

    data object AlreadyPermanent : RedeemError // 40932

    data object PlanUnavailable : RedeemError // 40933

    data object Expired : RedeemError // 41031

    data object Exhausted : RedeemError // 41032

    data object Voided : RedeemError // 41033

    /** 42901：[retryAfterSeconds] 来自响应头 `Retry-After`（秒）；缺失时为 null。 */
    data class RateLimited(val retryAfterSeconds: Long?) : RedeemError

    data object InvalidFormat : RedeemError // 42201，或客户端提交前发现为空

    /** 服务端还没有兑换接口（未上线）：无业务码的 404 / 405。 */
    data object ServiceMissing : RedeemError

    /** 连接失败、超时等。 */
    data object Network : RedeemError

    /** 5xx 等服务端故障。 */
    data object Server : RedeemError

    /** 未识别的错误（例如登录失效、未知业务码）。 */
    data class Unknown(val statusCode: Int?, val code: Int?) : RedeemError

    companion object {
        const val NOT_FOUND = 40430
        const val NOT_STARTED = 40930
        const val ALREADY_REDEEMED = 40931
        const val ALREADY_PERMANENT = 40932
        const val PLAN_UNAVAILABLE = 40933
        const val EXPIRED = 41031
        const val EXHAUSTED = 41032
        const val VOIDED = 41033
        const val RATE_LIMITED = 42901
        const val INVALID_FORMAT = 42201

        /** 把兑换请求抛出的异常映射为 [RedeemError]。 */
        fun from(error: Throwable): RedeemError {
            val failure = generateSequence(error) { it.cause }.take(8).filterIsInstance<NetworkFailure>().firstOrNull()
            val status = failure?.statusCode
            val code = failure?.code
            when (code) {
                NOT_FOUND -> return NotFound
                NOT_STARTED -> return NotStarted(startsAt(failure.responseBody))
                ALREADY_REDEEMED -> return AlreadyRedeemed
                ALREADY_PERMANENT -> return AlreadyPermanent
                PLAN_UNAVAILABLE -> return PlanUnavailable
                EXPIRED -> return Expired
                EXHAUSTED -> return Exhausted
                VOIDED -> return Voided
                RATE_LIMITED -> return RateLimited(retryAfter(failure.responseHeaders))
                INVALID_FORMAT -> return InvalidFormat
            }
            return when {
                status == 429 -> RateLimited(retryAfter(failure.responseHeaders))
                status == 422 && code == null -> InvalidFormat
                // 服务端未上线：路由不存在（axum 默认 404 / 405 无业务码）。
                (status == 404 || status == 405) && code == null -> ServiceMissing
                status != null && status in 500..599 -> Server
                status == null && error.networkErrorPresentation()?.kind.let { it == NetworkErrorKind.Connection || it == NetworkErrorKind.Timeout } -> Network
                else -> Unknown(status, code)
            }
        }

        /** `Retry-After`：只认秒数（服务端合同）；HTTP 日期形式按缺失处理。 */
        fun retryAfter(headers: Map<String, String>): Long? =
            headers.entries
                .firstOrNull { it.key.equals("retry-after", ignoreCase = true) }
                ?.value
                ?.trim()
                ?.toLongOrNull()
                ?.takeIf { it >= 0 }

        /** 40930 错误体的 `starts_at`：顶层或 `details` 内均可。 */
        fun startsAt(body: String?): Instant? {
            val obj = body?.let { runCatching { Json.parseToJsonElement(it) as? JsonObject }.getOrNull() } ?: return null
            return obj.instant("starts_at") ?: (obj["details"] as? JsonObject)?.instant("starts_at")
        }
    }
}

interface RedeemCodeRemote {
    /** [code] 已规范化；失败抛异常（由 [RedeemError.from] 映射）。 */
    suspend fun redeem(code: String): RedeemResult
}

class HttpRedeemCodeRemote(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : RedeemCodeRemote {
    override suspend fun redeem(code: String): RedeemResult {
        val token =
            session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
                ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")
        // X-Client-Platform / X-Client-Version 由 APIClient 统一附带（服务端记入兑换记录）。
        val raw = apiClient.post<RedeemCodeRequest, JsonElement>(ENDPOINT, RedeemCodeRequest(code), bearerToken = token)
        return RedeemResultJson.parse(raw)
    }

    companion object {
        val ENDPOINT = APIEndpoint(HTTPMethod.POST, "/api/redeem-codes/redeem")
    }
}

private fun JsonObject.string(key: String): String? =
    (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull?.trim()?.takeIf(String::isNotEmpty)

private fun JsonObject.instant(key: String): Instant? {
    val raw = string(key) ?: return null
    return runCatching { Instant.parse(raw) }.recoverCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull()
}
