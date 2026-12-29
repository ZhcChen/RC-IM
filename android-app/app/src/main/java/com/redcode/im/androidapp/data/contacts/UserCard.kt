package com.redcode.im.androidapp.data.contacts

import com.redcode.im.androidapp.core.model.Contact
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

/** 双方之间待处理好友申请的方向（相对当前登录用户）。 */
enum class PendingDirection { Incoming, Outgoing }

/** 扫码得到的用户名片领域模型：只含最小公开信息与好友关系。 */
data class UserCard(
    val contact: Contact,
    val isFriend: Boolean = false,
    val isSelf: Boolean = false,
    val pendingDirection: PendingDirection? = null,
)

/** `GET /users/{id}/card` 响应。 */
@Serializable
data class BackendUserCard(
    val id: String,
    val nickname: String? = null,
    val username: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("is_friend")
    val isFriend: Boolean = false,
    @SerialName("is_self")
    val isSelf: Boolean = false,
    @SerialName("has_pending_request")
    val hasPendingRequest: Boolean = false,
    @SerialName("pending_direction")
    val pendingDirection: String? = null,
    /** 019 FR-022：个人简介（本人或好友可见，陌生人省略）。 */
    val signature: String? = null,
) {
    fun toDomain(): UserCard {
        // 头像通过稳定路径 /users/{id}/avatar 获取；该路径同时充当头像缓存键与“有头像”标记
        val avatarKey = avatarUrl?.takeIf { it.isNotBlank() }
        return UserCard(
            contact =
                Contact(
                    userId = id,
                    accountName = firstText(username, id),
                    displayName = firstText(nickname, username, id),
                    avatarUrl = avatarKey,
                    avatarObjectKey = avatarKey,
                    signature = signature?.trim()?.takeIf { it.isNotEmpty() },
                ),
            isFriend = isFriend,
            isSelf = isSelf,
            pendingDirection =
                when {
                    !hasPendingRequest -> null
                    pendingDirection.equals("incoming", ignoreCase = true) -> PendingDirection.Incoming
                    else -> PendingDirection.Outgoing
                },
        )
    }
}

private fun firstText(vararg values: String?): String =
    values.firstOrNull { !it.isNullOrBlank() }?.trim().orEmpty()
