package com.redcode.im.androidapp.core.model

data class AuthUser(
    val id: String,
    val accountName: String,
    val displayName: String,
    val avatarUrl: String? = null,
    val avatarObjectKey: String? = null,
)

data class TokenPair(
    val accessToken: String,
    val refreshToken: String,
)

data class AuthSession(
    val user: AuthUser,
    val tokens: TokenPair,
)

data class AuthDevice(
    val deviceId: String,
    val deviceName: String,
    val platform: String,
    val lastSeenAt: String? = null,
    val createdAt: String? = null,
    val revokedAt: String? = null,
    val isCurrent: Boolean = false,
)

data class LoginHistoryRecord(
    val id: String,
    val ipAddress: String,
    val userAgent: String? = null,
    val loginMethod: String,
    val loginAt: String? = null,
    val logoutAt: String? = null,
    val sessionDuration: String? = null,
    val success: Boolean,
    val failureReason: String? = null,
    val deviceName: String? = null,
    val platform: String? = null,
    val locationCity: String? = null,
)
