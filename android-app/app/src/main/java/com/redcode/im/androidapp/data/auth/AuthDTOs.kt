package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.core.model.TokenPair
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonPrimitive
import kotlinx.serialization.json.contentOrNull

@Serializable
data class AccountDeactivatedResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class RevokeAuthDeviceResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class AccountRegistrationRequest(
    val username: String,
    val password: String,
    val nickname: String,
    @SerialName("device_name") val deviceName: String? = null,
    val platform: String? = null,
)

@Serializable
data class AccountLoginRequest(
    val username: String,
    val password: String,
    @SerialName("device_name") val deviceName: String? = null,
    val platform: String? = null,
)

@Serializable
data class RefreshTokenRequest(
    @SerialName("refresh_token")
    val refreshToken: String,
)

@Serializable
data class UpdateProfileRequest(
    val nickname: String,
)

@Serializable
data class ChangePasswordRequest(
    @SerialName("old_password") val oldPassword: String,
    @SerialName("new_password") val newPassword: String,
)

@Serializable
data class ChangePasswordResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class AvatarDirectUploadRequest(
    @SerialName("content_type")
    val contentType: String,
    @SerialName("file_size")
    val fileSize: Int,
)

@Serializable
data class AvatarUploadSignature(
    val url: String,
    val method: String = "PUT",
    val headers: Map<String, String> = emptyMap(),
    val key: String? = null,
)

@Serializable
data class AvatarDirectUploadResponse(
    val success: Boolean,
    val message: String = "",
    val key: String? = null,
    val signature: AvatarUploadSignature? = null,
)

@Serializable
data class AvatarUploadCommitRequest(
    val key: String,
    @SerialName("delete_previous")
    val deletePrevious: Boolean = true,
)

@Serializable
data class AvatarUploadCommitResponse(
    val success: Boolean,
    val message: String = "",
)

@Serializable
data class BackendAuthUser(
    val id: String,
    val username: String? = null,
    val email: String? = null,
    val nickname: String? = null,
    val status: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
) {
    fun toDomain(): AuthUser {
        val account = username ?: email ?: id
        return AuthUser(
            id = id,
            accountName = account,
            displayName = nickname?.takeIf { it.isNotBlank() } ?: account,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
        )
    }
}

@Serializable
data class BackendAuthSession(
    val token: String,
    @SerialName("refresh_token")
    val refreshToken: String? = null,
    val user: BackendAuthUser,
) {
    fun toDomain(): AuthSession =
        AuthSession(
            user = user.toDomain(),
            tokens =
                TokenPair(
                    accessToken = token,
                    refreshToken = refreshToken.orEmpty(),
                ),
        )
}

@Serializable
data class BackendAuthDevice(
    val deviceId: String,
    val deviceName: String,
    val platform: String,
    val lastSeenAt: String,
    val createdAt: String,
    val revokedAt: String? = null,
    val isCurrent: Boolean = false,
) {
    fun toDomain(): AuthDevice =
        AuthDevice(
            deviceId = deviceId,
            deviceName = deviceName.ifBlank { "unknown" },
            platform = platform,
            lastSeenAt = lastSeenAt,
            createdAt = createdAt,
            revokedAt = revokedAt,
            isCurrent = isCurrent,
        )
}

@Serializable
data class BackendLoginHistoryRecord(
    val id: String,
    @SerialName("user_id") val userId: String,
    @SerialName("ip_address") val ipAddress: String,
    @SerialName("user_agent") val userAgent: String? = null,
    @SerialName("login_method") val loginMethod: String,
    @SerialName("login_at") val loginAt: String,
    @SerialName("logout_at") val logoutAt: String? = null,
    @SerialName("session_duration") val sessionDuration: String? = null,
    val success: Boolean,
    @SerialName("failure_reason") val failureReason: String? = null,
    @SerialName("device_info") val deviceInfo: JsonObject? = null,
    @SerialName("location_info") val locationInfo: JsonObject? = null,
) {
    fun toDomain(): LoginHistoryRecord {
        val deviceName = deviceInfo?.get("device_name")?.jsonPrimitive?.contentOrNull
        val platform = deviceInfo?.get("platform")?.jsonPrimitive?.contentOrNull
        val locationCity =
            locationInfo?.get("city")?.jsonPrimitive?.contentOrNull
                ?: locationInfo?.get("region")?.jsonPrimitive?.contentOrNull
        return LoginHistoryRecord(
            id = id,
            ipAddress = ipAddress,
            userAgent = userAgent,
            loginMethod = loginMethod,
            loginAt = loginAt,
            logoutAt = logoutAt,
            sessionDuration = sessionDuration,
            success = success,
            failureReason = failureReason,
            deviceName = deviceName,
            platform = platform,
            locationCity = locationCity,
        )
    }
}
