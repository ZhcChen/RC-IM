package com.redcode.im.androidapp.data.blocked

import com.redcode.im.androidapp.core.model.BlockedUser
import kotlinx.serialization.Serializable

@Serializable
data class ListBlockedResponse(
    val items: List<BackendBlockedUserInfo>,
    val total: Long = 0,
)

@Serializable
data class BackendBlockedUserInfo(
    val userId: String,
    val username: String,
    val nickname: String? = null,
    val avatarUrl: String? = null,
    val signature: String? = null,
    val blockedAt: String? = null,
) {
    fun toDomain(): BlockedUser =
        BlockedUser(
            userId = userId,
            username = username,
            nickname = nickname,
            avatarUrl = avatarUrl,
            signature = signature,
            blockedAt = blockedAt,
        )
}
