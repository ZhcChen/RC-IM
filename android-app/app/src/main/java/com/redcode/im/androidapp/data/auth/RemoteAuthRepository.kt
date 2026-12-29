package com.redcode.im.androidapp.data.auth

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.core.validation.AccountName
import com.redcode.im.androidapp.core.validation.PasswordPolicy
import com.redcode.im.androidapp.core.validation.ValidationResult
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.core.config.RedCodeEnvironment

class RemoteAuthRepository(
    private val remoteDataSource: AuthRemoteDataSource,
    private val sessionStore: AuthSessionStore,
) : AuthRepository {
    override val session: StateFlow<AuthSession?> = sessionStore.session
    private val stateMutex = Mutex()
    private val refreshMutex = Mutex()
    private var generation = 0L
    private val previousTokens = mutableSetOf<String>()
    private val endReason = MutableStateFlow<SessionEndReason?>(null)
    override val sessionEndReason: StateFlow<SessionEndReason?> = endReason.asStateFlow()

    override fun clearSessionEndReason() {
        endReason.value = null
    }

    override suspend fun login(accountName: String, password: String): AuthSession {
        val username = validateCredentials(accountName, password)
        val loginGeneration = stateMutex.withLock {
            previousTokens.clear()
            ++generation
        }
        val loggedIn = remoteDataSource.login(username, password).toDomain()
        return stateMutex.withLock {
            check(generation == loginGeneration) { AppText.string(R.string.login_request_expired) }
            sessionStore.save(loggedIn)
            endReason.value = null
            loggedIn
        }
    }

    override suspend fun register(accountName: String, password: String, nickname: String): AuthSession {
        val username = validateCredentials(accountName, password)
        val normalizedNickname = nickname.trim().ifBlank { username }
        require(normalizedNickname.length <= 50) { AppText.string(R.string.g3_nickname_too_long) }
        remoteDataSource.register(username = username, password = password, nickname = normalizedNickname)
        return login(username, password)
    }

    override suspend fun restoreSession(): AuthSession? {
        val snapshot = stateMutex.withLock { (session.value ?: return null) to generation }
        val stored = snapshot.first
        val restoredUser = try {
            remoteDataSource.me(stored.tokens.accessToken).toDomain()
        } catch (error: Exception) {
            if (error is CancellationException) throw error
            if (error is NetworkFailure && error.statusCode == 401) {
                try {
                    refreshAccessToken(stored.tokens.accessToken, SessionEndReason.isDeletedAccountTokenMessage(error.message))
                } catch (refreshError: Exception) {
                    if (refreshError is CancellationException) throw refreshError
                    // Transient refresh failures keep the persisted session for offline use.
                }
            }
            return session.value
        }
        return stateMutex.withLock {
            val current = session.value
            if (generation == snapshot.second && current?.user == stored.user && restoredUser.id == stored.user.id) {
                sessionStore.save(current.copy(user = restoredUser))
            }
            session.value
        }
    }

    override suspend fun refreshAccessToken(staleToken: String, accountDeletedHint: Boolean): String? = refreshMutex.withLock {
        val snapshot = stateMutex.withLock {
            val current = session.value ?: return null
            if (staleToken != current.tokens.accessToken && staleToken !in previousTokens) return null
            if (staleToken != current.tokens.accessToken) return current.tokens.accessToken
            current to generation
        }
        val stored = snapshot.first
        val refreshed = try {
            if (stored.tokens.refreshToken.isBlank()) {
                endSessionIfUnchanged(stored, snapshot.second, SessionEndReason.Expired)
                return null
            }
            remoteDataSource.refresh(stored.tokens.refreshToken).toDomain().also {
                if (it.user.id != stored.user.id) throw NetworkFailure(statusCode = 401, message = AppText.string(R.string.g3_refresh_account_mismatch), clientLocalized = true)
            }
        } catch (error: Exception) {
            if (error is CancellationException) throw error
            // 011 T044（对齐 T091）：刷新被拒按 401 / 403 / 404(40410) 区分原因退出；离线、超时、5xx、429 保留会话。
            val reason = SessionEndReason.fromRefreshFailure(error, accountDeletedHint) ?: throw error
            endSessionIfUnchanged(stored, snapshot.second, reason)
            return null
        }
        stateMutex.withLock {
            val current = session.value
            if (generation != snapshot.second || current?.tokens != stored.tokens) return null
            previousTokens += stored.tokens.accessToken
            sessionStore.save(refreshed.copy(user = current.user))
            refreshed.tokens.accessToken
        }
    }

    /** 会话仍是刷新前那一份时才结束（别的路径已换号 / 已退出则不动），多条请求同时被拒只结束一次。 */
    private suspend fun endSessionIfUnchanged(stored: AuthSession, expectedGeneration: Long, reason: SessionEndReason) {
        stateMutex.withLock {
            if (generation == expectedGeneration && session.value?.tokens == stored.tokens) {
                ++generation
                previousTokens.clear()
                sessionStore.clear()
                endReason.value = reason
            }
        }
    }

    override suspend fun endSession(reason: SessionEndReason) {
        stateMutex.withLock {
            if (session.value == null) return
            ++generation
            previousTokens.clear()
            sessionStore.clear()
            endReason.value = reason
        }
    }

    override suspend fun updateProfile(nickname: String): AuthSession {
        val (current, operationGeneration) = stateMutex.withLock {
            (session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))) to generation
        }
        val normalizedNickname = nickname.trim()
        require(normalizedNickname.isNotBlank()) { AppText.string(R.string.g3_nickname_empty) }
        require(normalizedNickname.length <= 50) { AppText.string(R.string.g3_nickname_too_long) }
        val updatedUser = remoteDataSource.updateProfile(current.tokens.accessToken, normalizedNickname).toDomain()
        return saveUserIfCurrent(current, updatedUser, operationGeneration)
    }

    override suspend fun changePassword(currentPassword: String, newPassword: String) {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        remoteDataSource.changePassword(current.tokens.accessToken, currentPassword, newPassword)
    }

    override suspend fun deactivateAccount(): String {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return remoteDataSource.deactivate(current.tokens.accessToken)
    }

    override suspend fun listAuthDevices(): List<AuthDevice> {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return remoteDataSource.listAuthDevices(current.tokens.accessToken).map { it.toDomain() }
    }

    override suspend fun revokeAuthDevice(deviceId: String) {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        remoteDataSource.revokeAuthDevice(current.tokens.accessToken, deviceId)
    }

    override suspend fun loginHistory(): List<LoginHistoryRecord> {
        val current = session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))
        return remoteDataSource
            .loginHistory(current.tokens.accessToken, current.user.id)
            .map { it.toDomain() }
    }

    override suspend fun updateAvatar(bytes: ByteArray, contentType: String): AuthSession {
        val (current, operationGeneration) = stateMutex.withLock {
            (session.value ?: throw IllegalStateException(AppText.string(R.string.g3_session_expired))) to generation
        }
        require(bytes.isNotEmpty()) { AppText.string(R.string.g3_avatar_file_empty) }
        require(bytes.size <= MAX_AVATAR_BYTES) { AppText.string(R.string.g3_avatar_too_large) }
        require(contentType.lowercase() in SUPPORTED_AVATAR_TYPES) { AppText.string(R.string.g3_avatar_format_unsupported) }
        val updatedUser = remoteDataSource.updateAvatar(current.tokens.accessToken, bytes, contentType).toDomain()
        return saveUserIfCurrent(current, updatedUser, operationGeneration)
    }

    override suspend fun logout() {
        stateMutex.withLock {
            ++generation
            previousTokens.clear()
            sessionStore.clear()
            endReason.value = null
        }
    }

    private suspend fun saveUserIfCurrent(original: AuthSession, user: com.redcode.im.androidapp.core.model.AuthUser, operationGeneration: Long): AuthSession =
        stateMutex.withLock {
            val current = session.value
            check(generation == operationGeneration && current?.user?.id == original.user.id &&
                (current.tokens.accessToken == original.tokens.accessToken || original.tokens.accessToken in previousTokens)) {
                AppText.string(R.string.login_request_expired)
            }
            require(user.id == current.user.id) { AppText.string(R.string.g3_account_mismatch) }
            current.copy(user = user).also { sessionStore.save(it) }
        }

    private fun validateCredentials(accountName: String, password: String): String {
        val normalized = AccountName.normalize(accountName).lowercase()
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

    companion object {
        fun http(environment: RedCodeEnvironment, store: AuthSessionStore, deviceName: String? = null, platform: String? = null): RemoteAuthRepository {
            lateinit var repository: RemoteAuthRepository
            val client = APIClient(environment, refreshAccessToken = { token, deletedHint -> repository.refreshAccessToken(token, deletedHint) })
            repository = RemoteAuthRepository(HttpAuthRemoteDataSource(client, deviceName, platform), store)
            return repository
        }

        const val MAX_AVATAR_BYTES = 5 * 1024 * 1024
        val SUPPORTED_AVATAR_TYPES = setOf("image/png", "image/jpeg", "image/jpg", "image/webp", "image/gif", "image/heic", "image/heif")
    }
}
