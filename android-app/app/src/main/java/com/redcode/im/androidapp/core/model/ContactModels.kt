package com.redcode.im.androidapp.core.model

data class Contact(
    val userId: String,
    val accountName: String,
    val displayName: String,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
    val remark: String? = null,
    val signature: String? = null,
    val status: String? = null,
    /** 对方自己设置的昵称（[displayName] 已按“备注 > 昵称 > 账号”合成，这里保留原昵称供“备注优先、保留原昵称”显示）。 */
    val nickname: String? = null,
    /**
     * 手机号（011 FR-024）：服务端按对方 `phone_visibility` 决定是否返回（`/users/{id}`、`/users/search`）；
     * 为 null 表示不可见或旧服务端，界面不显示该行。
     */
    val phone: String? = null,
    /** 019 FR-015：对方已注销账号（好友列表保留并标“已注销”，私聊输入框禁用）。 */
    val accountDeleted: Boolean = false,
)

enum class FriendRequestStatus {
    Pending,
    Accepted,
    Declined,
    Withdrawn,
}

data class FriendRequest(
    val id: String,
    val status: FriendRequestStatus,
    val counterpartyUserId: String,
    val counterpartyDisplayName: String,
    val message: String? = null,
    val isIncoming: Boolean = true,
    val counterpartyAccountName: String? = null,
    val counterpartyAvatarUrl: String? = null,
    val counterpartyAvatarObjectKey: String? = null,
    val counterpartySignature: String? = null,
    val createdAt: String? = null,
    val respondedAt: String? = null,
) {
    val isPending: Boolean
        get() = status == FriendRequestStatus.Pending
}
