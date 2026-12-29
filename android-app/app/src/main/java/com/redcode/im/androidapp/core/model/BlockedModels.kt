package com.redcode.im.androidapp.core.model

data class BlockedUser(
    val userId: String,
    val username: String,
    val nickname: String? = null,
    val avatarUrl: String? = null,
    val signature: String? = null,
    val blockedAt: String? = null,
) {
    val displayName: String
        get() = nickname?.takeIf { it.isNotBlank() } ?: username
}
