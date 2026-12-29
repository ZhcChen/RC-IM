package com.redcode.im.androidapp.data.contacts

import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable

@Serializable
data class BackendUser(
    val id: String,
    val username: String? = null,
    val email: String? = null,
    val nickname: String? = null,
    @SerialName("avatar_url")
    val avatarUrl: String? = null,
    @SerialName("avatar_object_key")
    val avatarObjectKey: String? = null,
    val signature: String? = null,
    val status: String? = null,
    /** 011 FR-024：仅当账号是手机号且对方隐私允许时出现（旧服务端没有该字段）。 */
    val phone: String? = null,
    /** 019 FR-015：对方已注销（好友关系保留，昵称为保留的原昵称）。 */
    @SerialName("account_deleted")
    val accountDeleted: Boolean = false,
) {
    fun toContact(remark: String? = null): Contact {
        val accountName = firstNotBlank(username, email, id)
        val baseName = firstNotBlank(remark, nickname, username, email, id)
        return Contact(
            userId = id,
            accountName = accountName,
            // 019：已注销联系人显示“昵称（已注销）”（备注优先）。
            displayName =
                if (accountDeleted) {
                    com.redcode.im.androidapp.ui.i18n.AppText.string(com.redcode.im.androidapp.R.string.v4_019c_name_account_deleted, baseName)
                } else {
                    baseName
                },
            accountDeleted = accountDeleted,
            avatarUrl = avatarUrl,
            avatarObjectKey = avatarObjectKey,
            remark = remark?.takeIf { it.isNotBlank() },
            signature = signature,
            status = status,
            nickname = nickname?.trim()?.takeIf { it.isNotEmpty() },
            phone = phone?.trim()?.takeIf { it.isNotEmpty() },
        )
    }
}

@Serializable
data class BackendFriendInfo(
    val id: String = "",
    val user: BackendUser,
    val remark: String? = null,
    @SerialName("friend_remark")
    val friendRemark: String? = null,
) {
    fun toContact(): Contact =
        user.toContact(remark = firstNotBlank(friendRemark, remark).ifBlank { null })
}

@Serializable
data class BackendFriendRequest(
    val id: String,
    val requester: BackendUser,
    val addressee: BackendUser,
    val status: String = "pending",
    val message: String? = null,
    @SerialName("is_incoming")
    val isIncoming: Boolean = false,
    @SerialName("created_at")
    val createdAt: String? = null,
    @SerialName("responded_at")
    val respondedAt: String? = null,
) {
    fun toDomain(): FriendRequest {
        val counterparty = if (isIncoming) requester else addressee
        val counterpartyContact = counterparty.toContact()
        return FriendRequest(
            id = id,
            status = status.toFriendRequestStatus(),
            counterpartyUserId = counterparty.id,
            counterpartyDisplayName = counterpartyContact.displayName,
            message = message,
            isIncoming = isIncoming,
            counterpartyAccountName = counterpartyContact.accountName,
            counterpartyAvatarUrl = counterpartyContact.avatarUrl,
            counterpartyAvatarObjectKey = counterpartyContact.avatarObjectKey,
            counterpartySignature = counterpartyContact.signature,
            createdAt = createdAt,
            respondedAt = respondedAt,
        )
    }
}

@Serializable
data class CreateFriendRequestPayload(
    @SerialName("target_user_id")
    val targetUserId: String,
    val message: String? = null,
)

@Serializable
data class RespondFriendRequestPayload(
    val action: String,
)

@Serializable
data class EnsurePrivateChatResponse(
    @SerialName("room_id")
    val roomId: String,
    @SerialName("room_name")
    val roomName: String? = null,
    @SerialName("friend_id")
    val friendId: String? = null,
    @SerialName("friend_avatar")
    val friendAvatar: String? = null,
    @SerialName("friend_avatar_object_key")
    val friendAvatarObjectKey: String? = null,
)

@Serializable
data class UpdateFriendRemarkRequest(
    val remark: String? = null,
)

@Serializable
data class UpdateFriendRemarkResponse(
    val remark: String? = null,
)

@Serializable
data class DeleteFriendResponse(
    val success: Boolean = false,
    val message: String = "",
)

private fun String?.toFriendRequestStatus(): FriendRequestStatus =
    when (this?.lowercase()) {
        "accepted" -> FriendRequestStatus.Accepted
        "declined" -> FriendRequestStatus.Declined
        "withdrawn" -> FriendRequestStatus.Withdrawn
        else -> FriendRequestStatus.Pending
    }

private fun firstNotBlank(vararg values: String?): String =
    values.firstOrNull { !it.isNullOrBlank() }.orEmpty()
