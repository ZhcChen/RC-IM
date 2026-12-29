package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.core.validation.AccountName
import com.redcode.im.androidapp.core.validation.PasswordPolicy
import com.redcode.im.androidapp.core.validation.ValidationResult
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

class InMemoryAuthRepository(
    private val initialAuthDevices: Map<String, List<AuthDevice>> = emptyMap(),
) : AuthRepository {
    private val accounts = linkedMapOf<String, String>()
    private val authDevicesByAccount =
        initialAuthDevices.mapValues { (_, devices) -> devices.toMutableList() }.toMutableMap()
    private val _session = MutableStateFlow<AuthSession?>(null)
    override val session: StateFlow<AuthSession?> = _session.asStateFlow()

    override suspend fun login(accountName: String, password: String): AuthSession {
        val normalized = validateCredentials(accountName, password)
        if (accounts[normalized] != password) {
            throw IllegalArgumentException(AppText.string(R.string.g3_wrong_credentials))
        }
        return createSession(normalized).also { _session.value = it }
    }

    override suspend fun register(accountName: String, password: String, nickname: String): AuthSession {
        val normalized = validateCredentials(accountName, password)
        require(!accounts.containsKey(normalized)) { AppText.string(R.string.g3_account_exists) }
        accounts[normalized] = password
        return createSession(normalized, nickname.trim().ifBlank { normalized }).also { _session.value = it }
    }

    override suspend fun logout() {
        _session.value = null
    }

    override suspend fun updateProfile(nickname: String): AuthSession {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        val normalizedNickname = nickname.trim()
        require(normalizedNickname.isNotBlank()) { AppText.string(R.string.g3_nickname_empty) }
        require(normalizedNickname.length <= 50) { AppText.string(R.string.g3_nickname_too_long) }
        return current.copy(user = current.user.copy(displayName = normalizedNickname)).also { _session.value = it }
    }

    override suspend fun changePassword(currentPassword: String, newPassword: String) {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        val accountName = current.user.accountName
        require(accounts[accountName] == currentPassword) { AppText.string(R.string.g3_old_password_wrong) }
        when (val result = PasswordPolicy.validate(newPassword)) {
            ValidationResult.Valid -> Unit
            is ValidationResult.Invalid -> throw IllegalArgumentException(result.message)
        }
        accounts[accountName] = newPassword
    }

    override suspend fun deactivateAccount(): String {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        require(accounts.remove(current.user.accountName) != null) { AppText.string(R.string.g3_account_not_found) }
        return "Account deactivated"
    }

    override suspend fun listAuthDevices(): List<AuthDevice> {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return authDevicesByAccount[current.user.accountName].orEmpty().sortedByDescending { it.lastSeenAt }
    }

    override suspend fun revokeAuthDevice(deviceId: String) {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        val devices = authDevicesByAccount[current.user.accountName] ?: throw IllegalArgumentException(AppText.string(R.string.g3_device_not_found))
        val device = devices.firstOrNull { it.deviceId == deviceId } ?: throw IllegalArgumentException(AppText.string(R.string.g3_device_not_found))
        require(!device.isCurrent) { AppText.string(R.string.g3_cannot_revoke_current_device) }
        require(device.revokedAt == null) { AppText.string(R.string.g3_device_not_found) }
        val now = java.time.Instant.now().toString()
        devices.replaceAll { existing ->
            if (existing.deviceId == deviceId) existing.copy(revokedAt = now) else existing
        }
    }

    override suspend fun loginHistory(): List<LoginHistoryRecord> {
        _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return emptyList()
    }

    override suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession {
        val current = _session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        require(bytes.isNotEmpty()) { AppText.string(R.string.g3_avatar_file_empty) }
        return current.copy(user = current.user.copy(avatarObjectKey = "avatars/${current.user.id}/local-avatar")).also { _session.value = it }
    }

    private fun validateCredentials(accountName: String, password: String): String {
        val normalized = AccountName.normalize(accountName)
        when (val result = AccountName.validate(normalized)) {
            ValidationResult.Valid -> Unit
            is ValidationResult.Invalid -> throw IllegalArgumentException(result.message)
        }
        when (val result = PasswordPolicy.validate(password)) {
            ValidationResult.Valid -> Unit
            is ValidationResult.Invalid -> throw IllegalArgumentException(result.message)
        }
        return normalized
    }

    private fun createSession(accountName: String, displayName: String = accountName): AuthSession =
        AuthSession(
            user =
                AuthUser(
                    id = "user-$accountName",
                    accountName = accountName,
                    displayName = displayName,
                ),
            tokens =
                TokenPair(
                    accessToken = "access-$accountName",
                    refreshToken = "refresh-$accountName",
                ),
        ).also { ensureCurrentDevice(accountName) }

    private fun ensureCurrentDevice(accountName: String) {
        val now = java.time.Instant.now().toString()
        val devices = authDevicesByAccount.getOrPut(accountName) { mutableListOf() }
        val current = devices.firstOrNull { it.isCurrent }
        if (current != null) {
            devices.replaceAll { existing ->
                if (existing.deviceId == current.deviceId) {
                    existing.copy(lastSeenAt = now, revokedAt = null, isCurrent = true)
                } else {
                    existing
                }
            }
            return
        }
        devices +=
            AuthDevice(
                deviceId = "device-current",
                deviceName = "Android 测试机",
                platform = "android",
                lastSeenAt = now,
                createdAt = now,
                isCurrent = true,
            )
    }
}
