package com.redcode.im.androidapp.data.profile

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.Serializable

/**
 * 019 FR-022：个人简介。`PATCH /users/me {signature}`：去首尾空白后最多 70 个字符（按 Unicode 字符计，
 * 中文 / emoji 各算 1 个），空串表示清空。`GET /auth/me` 返回当前简介（`/users/me` 没有 GET）。
 */
object ProfileSignatureRules {
    const val MAX_CHARS = 70

    /** 按 Unicode code point 计数（与服务端 `chars().count()` 一致）。 */
    fun length(value: String): Int = value.codePointCount(0, value.length)

    fun normalized(value: String): String = value.trim()

    fun remaining(value: String): Int = MAX_CHARS - length(normalized(value))

    fun isValid(value: String): Boolean = length(normalized(value)) <= MAX_CHARS

    /**
     * 输入时的截断：超过上限时按 code point 截到上限（不截断代理对）。首尾空白不计入，
     * 所以只在去空白后仍超长时截断尾部。
     */
    fun clampInput(value: String): String {
        if (length(value.trim()) <= MAX_CHARS) return value
        val leading = value.length - value.trimStart().length
        val body = value.substring(leading)
        val end = body.offsetByCodePoints(0, MAX_CHARS)
        return value.substring(0, leading) + body.substring(0, end)
    }
}

@Serializable
data class UpdateSignatureRequest(val signature: String)

@Serializable
data class BackendMeSignature(val signature: String? = null)

interface ProfileSignatureRepository {
    suspend fun load(): String?

    /** 保存并返回服务端存储后的值（空串 / null 表示已清空）。 */
    suspend fun save(signature: String): String?
}

class HttpProfileSignatureRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : ProfileSignatureRepository {
    private fun token(): String = session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: error("not signed in")

    override suspend fun load(): String? =
        apiClient.get<BackendMeSignature>(APIEndpoint(HTTPMethod.GET, "/auth/me"), bearerToken = token()).signature?.trim()?.takeIf { it.isNotEmpty() }

    override suspend fun save(signature: String): String? {
        val normalized = ProfileSignatureRules.normalized(signature)
        require(ProfileSignatureRules.isValid(normalized)) { "signature too long" }
        return apiClient.patch<UpdateSignatureRequest, BackendMeSignature>(
            APIEndpoint(HTTPMethod.PATCH, "/users/me"),
            UpdateSignatureRequest(normalized),
            bearerToken = token(),
        ).signature?.trim()?.takeIf { it.isNotEmpty() }
    }
}

class InMemoryProfileSignatureRepository(private var value: String? = null) : ProfileSignatureRepository {
    override suspend fun load(): String? = value

    override suspend fun save(signature: String): String? {
        val normalized = ProfileSignatureRules.normalized(signature)
        require(ProfileSignatureRules.isValid(normalized)) { "signature too long" }
        value = normalized.takeIf { it.isNotEmpty() }
        return value
    }
}
