package com.redcode.im.androidapp.data.qr

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.contacts.BackendUserCard
import com.redcode.im.androidapp.data.contacts.UserCard
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive

/**
 * 019 FR-023：个人二维码令牌。二维码内容用 [qrContent]（`redcode-im://u/{token}`），[url] 为网页落地地址。
 * 重置后旧令牌立即失效，其它在线设备收到 WS `user_qr_token_update`（字段同本结构）。
 */
data class UserQrToken(
    val token: String,
    val createdAt: String? = null,
    val url: String? = null,
    val qrContent: String,
)

@Serializable
data class BackendUserQrToken(
    val token: String,
    @SerialName("created_at")
    val createdAt: String? = null,
    val url: String? = null,
    @SerialName("qr_content")
    val qrContent: String? = null,
) {
    fun toDomain(): UserQrToken? {
        val value = token.trim().takeIf { it.isNotEmpty() } ?: return null
        return UserQrToken(
            token = value,
            createdAt = createdAt,
            url = url,
            qrContent = qrContent?.trim()?.takeIf { it.isNotEmpty() } ?: "redcode-im://u/$value",
        )
    }
}

/** WS `user_qr_token_update` 载荷解析；缺 token 时返回 null。 */
fun userQrTokenFromEvent(payload: JsonObject): UserQrToken? {
    fun field(name: String): String? = payload[name]?.let { runCatching { it.jsonPrimitive.contentOrNull }.getOrNull() }
    val token = field("token") ?: return null
    return BackendUserQrToken(token = token, createdAt = field("created_at"), url = field("url"), qrContent = field("qr_content")).toDomain()
}

/** 二维码已失效：服务端 404 + 业务码 40411（令牌已重置 / 不存在 / 主人已注销，或旧码过渡期已关闭）。 */
fun Throwable.isUserQrCodeInvalid(): Boolean = this is NetworkFailure && statusCode == 404 && code == USER_QR_INVALID_CODE

const val USER_QR_INVALID_CODE = 40411

interface UserQrRepository {
    suspend fun current(): UserQrToken

    suspend fun reset(): UserQrToken

    /** 扫描新码：`GET /users/qr/{token}/card`。 */
    suspend fun cardByToken(token: String): UserCard

    /** 扫描旧版固定内容码：`GET /users/{uuid}/card?source=qr`（过渡开关关闭后 404/40411）。 */
    suspend fun cardByLegacyUserId(userId: String): UserCard
}

class HttpUserQrRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : UserQrRepository {
    private fun token(): String = session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: error("not signed in")

    override suspend fun current(): UserQrToken =
        apiClient.get<BackendUserQrToken>(APIEndpoint(HTTPMethod.GET, "/users/me/qr-token"), bearerToken = token()).toDomain()
            ?: error("empty qr token")

    override suspend fun reset(): UserQrToken =
        apiClient.post<Map<String, String>, BackendUserQrToken>(APIEndpoint(HTTPMethod.POST, "/users/me/qr-token/reset"), emptyMap(), bearerToken = token()).toDomain()
            ?: error("empty qr token")

    override suspend fun cardByToken(token: String): UserCard =
        apiClient.get<BackendUserCard>(APIEndpoint(HTTPMethod.GET, "/users/qr/$token/card"), bearerToken = token()).toDomain()

    override suspend fun cardByLegacyUserId(userId: String): UserCard =
        apiClient.get<BackendUserCard>(APIEndpoint(HTTPMethod.GET, "/users/$userId/card", mapOf("source" to "qr")), bearerToken = token()).toDomain()
}
