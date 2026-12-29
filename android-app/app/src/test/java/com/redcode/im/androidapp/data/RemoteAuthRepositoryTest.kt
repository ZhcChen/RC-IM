package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.auth.AuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.BackendAuthSession
import com.redcode.im.androidapp.data.auth.BackendAuthUser
import com.redcode.im.androidapp.data.auth.BackendAuthDevice
import com.redcode.im.androidapp.data.auth.BackendLoginHistoryRecord
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import com.redcode.im.androidapp.data.auth.InMemoryAuthSessionStore
import com.redcode.im.androidapp.data.auth.RemoteAuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runCurrent
import java.io.IOException

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class RemoteAuthRepositoryTest {
    private fun initialSession() = BackendAuthSession("expired", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()

    @Test
    fun delayedRestore_doesNotRollBackNewProfile() = runTest {
        val gate = CompletableDeferred<Unit>()
        val remote = FakeAuthRemoteDataSource().apply { meGate = gate }
        val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore(initialSession()))
        val pending = async { repository.restoreSession() }
        runCurrent()
        val updated = repository.updateProfile("新昵称")
        gate.complete(Unit)
        assertEquals(updated, pending.await())
        assertEquals(updated, repository.session.value)
    }

    @Test
    fun delayedRefresh_preservesProfileUpdatedInFlight() = runTest {
        val gate = CompletableDeferred<Unit>()
        val remote = FakeAuthRemoteDataSource().apply { refreshGate = gate }
        val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore(initialSession()))
        val pending = async { repository.refreshAccessToken("expired") }
        runCurrent()
        repository.updateProfile("新昵称")
        gate.complete(Unit)
        assertEquals("token-refreshed", pending.await())
        assertEquals("新昵称", repository.session.value?.user?.displayName)
    }

    @Test
    fun restoreSession_networkAndServerFailuresKeepSessionWithoutRefresh() = runTest {
        for (failure in listOf(IOException("offline"), NetworkFailure(statusCode = 503, message = "unavailable"))) {
            val initial = initialSession()
            val remote = FakeAuthRemoteDataSource().apply { meError = failure }
            val store = InMemoryAuthSessionStore(initial)
            assertEquals(initial, RemoteAuthRepository(remote, store).restoreSession())
            assertEquals(initial, store.session.value)
            assertEquals(0, remote.refreshCalls)
        }
    }

    @Test
    fun restoreSession_transientRefreshFailureAndCancellationKeepSession() = runTest {
        for (failure in listOf(IOException("offline"), NetworkFailure(statusCode = 503, message = "unavailable"), CancellationException("cancelled"))) {
            val initial = initialSession()
            val remote = FakeAuthRemoteDataSource().apply { meFailure = true; refreshError = failure }
            val store = InMemoryAuthSessionStore(initial)
            val result = runCatching { RemoteAuthRepository(remote, store).restoreSession() }
            if (failure is CancellationException) assertTrue(result.exceptionOrNull() is CancellationException)
            else assertEquals(initial, result.getOrThrow())
            assertEquals(initial, store.session.value)
        }
    }

    @Test
    fun restoreSession_cancellationDoesNotRefreshOrClear() = runTest {
        val initial = initialSession()
        val remote = FakeAuthRemoteDataSource().apply { meError = CancellationException("cancelled") }
        val store = InMemoryAuthSessionStore(initial)
        assertTrue(runCatching { RemoteAuthRepository(remote, store).restoreSession() }.exceptionOrNull() is CancellationException)
        assertEquals(initial, store.session.value)
        assertEquals(0, remote.refreshCalls)
    }

    @Test
    fun concurrentRefresh_reusesOneResult() = runTest {
        val gate = CompletableDeferred<Unit>()
        val remote = FakeAuthRemoteDataSource().apply { refreshGate = gate }
        val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore(initialSession()))
        val first = async { repository.refreshAccessToken("expired") }
        val second = async { repository.refreshAccessToken("expired") }
        runCurrent()
        assertEquals(1, remote.refreshCalls)
        gate.complete(Unit)
        assertEquals("token-refreshed", first.await())
        assertEquals("token-refreshed", second.await())
        assertEquals(1, remote.refreshCalls)
    }

    @Test
    fun refreshInFlight_cannotRestoreLogoutOrNewAccount() = runTest {
        for (newLogin in listOf(false, true)) {
            val gate = CompletableDeferred<Unit>()
            val remote = FakeAuthRemoteDataSource().apply { refreshGate = gate }
            val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore(initialSession()))
            val pending = async { repository.refreshAccessToken("expired") }
            runCurrent()
            repository.logout()
            if (newLogin) repository.login("another", "password1")
            val expected = repository.session.value
            gate.complete(Unit)
            assertNull(pending.await())
            assertEquals(expected, repository.session.value)
            assertNull(repository.refreshAccessToken("expired"))
        }
    }

    @Test
    fun restoreInFlight_cannotRestoreLogoutOrReplaceNewAccount() = runTest {
        for (newLogin in listOf(false, true)) {
            val gate = CompletableDeferred<Unit>()
            val remote = FakeAuthRemoteDataSource().apply { meGate = gate }
            val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore(initialSession()))
            val pending = async { repository.restoreSession() }
            runCurrent()
            repository.logout()
            if (newLogin) repository.login("another", "password1")
            val expected = repository.session.value
            gate.complete(Unit)
            assertEquals(expected, pending.await())
            assertEquals(expected, repository.session.value)
        }
    }

    @Test
    fun login_validatesCredentialsAndStoresSession() =
        runTest {
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore()
            val repository = RemoteAuthRepository(remote, store)

            val session = repository.login("  Tester  ", "password1")

            assertEquals("tester", remote.loginCalls.single().first)
            assertEquals("token-tester", session.tokens.accessToken)
            assertEquals(session, store.session.value)
        }

    @Test
    fun register_createsUserThenLogsInAndStoresSession() =
        runTest {
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore()
            val repository = RemoteAuthRepository(remote, store)

            val session = repository.register("tester", "password1", "Tester Name")

            assertEquals("tester", remote.registerCalls.single().username)
            assertEquals("Tester Name", remote.registerCalls.single().nickname)
            assertEquals("tester", remote.loginCalls.single().first)
            assertEquals("tester", session.user.accountName)
            assertEquals(session, repository.session.value)
        }

    @Test
    fun logout_clearsStoredSession() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource(), store)

            repository.logout()

            assertNull(repository.session.value)
        }

    @Test
    fun restoreSession_refreshesWhenAccessTokenIsExpired() =
        runTest {
            val initial = BackendAuthSession("expired", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource().apply { meFailure = true }
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val restored = repository.restoreSession()

            assertEquals("token-refreshed", restored?.tokens?.accessToken)
            assertEquals(restored, store.session.value)
        }

    @Test
    fun restoreSession_clearsInvalidSessionWhenRefreshFails() =
        runTest {
            val initial = BackendAuthSession("expired", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource().apply { meFailure = true; refreshFailure = true }
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            assertNull(repository.restoreSession())
            assertNull(store.session.value)
        }

    /** 011 T044（对齐 T091）：刷新被拒按 401 / 403 / 404(40410) 区分原因结束会话；暂时失败保留会话、无原因。 */
    @Test
    fun refreshRejected_endsSessionWithReason() = runTest {
        val cases =
            listOf(
                NetworkFailure(statusCode = 401, message = "refresh expired", code = 40002) to SessionEndReason.Revoked,
                NetworkFailure(statusCode = 403, message = "La cuenta ha sido bloqueada", code = 40301) to SessionEndReason.Banned,
                NetworkFailure(statusCode = 404, message = "not found", code = 40401) to SessionEndReason.AccountDeleted,
                NetworkFailure(statusCode = 404, message = "deleted", code = 40410) to SessionEndReason.AccountDeleted,
            )
        for ((failure, reason) in cases) {
            val remote = FakeAuthRemoteDataSource().apply { refreshError = failure }
            val store = InMemoryAuthSessionStore(initialSession())
            val repository = RemoteAuthRepository(remote, store)
            assertNull(repository.refreshAccessToken("expired"))
            assertNull(store.session.value)
            assertEquals(reason, repository.sessionEndReason.value)
            // 被拒令牌已无会话：再来的请求不再刷新，原因保持。
            assertNull(repository.refreshAccessToken("expired"))
            assertEquals(1, remote.refreshCalls)
            assertEquals(reason, repository.sessionEndReason.value)
        }
    }

    @Test
    fun refreshRejected_deletedHintAndMissingRefreshToken() = runTest {
        val hinted = RemoteAuthRepository(FakeAuthRemoteDataSource().apply { refreshFailure = true }, InMemoryAuthSessionStore(initialSession()))
        assertNull(hinted.refreshAccessToken("expired", accountDeletedHint = true))
        assertEquals(SessionEndReason.AccountDeleted, hinted.sessionEndReason.value)

        val noRefresh = BackendAuthSession("expired", "", BackendAuthUser("user-1", username = "tester")).toDomain()
        val remote = FakeAuthRemoteDataSource()
        val expired = RemoteAuthRepository(remote, InMemoryAuthSessionStore(noRefresh))
        assertNull(expired.refreshAccessToken("expired"))
        assertEquals(SessionEndReason.Expired, expired.sessionEndReason.value)
        assertEquals(0, remote.refreshCalls)
    }

    @Test
    fun refreshTransientFailure_keepsSessionWithoutReason() = runTest {
        val transient =
            listOf(
                IOException("offline"),
                NetworkFailure(statusCode = 503, message = "busy"),
                NetworkFailure(statusCode = 429, message = "slow"),
                // 网关 / WAF / 切流返回的裸 403、404（无业务码或业务码不符）不能当成封禁 / 删号。
                NetworkFailure(statusCode = 403, message = "<html>Forbidden</html>"),
                NetworkFailure(statusCode = 404, message = "<html>Not Found</html>"),
                NetworkFailure(statusCode = 403, message = "forbidden", code = 40302),
                NetworkFailure(statusCode = 404, message = "route", code = 40411),
            )
        for (failure in transient) {
            val initial = initialSession()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource().apply { refreshError = failure }, store)
            assertTrue(runCatching { repository.refreshAccessToken("expired") }.isFailure)
            assertEquals(initial, store.session.value)
            assertNull(repository.sessionEndReason.value)
        }
    }

    @Test
    fun endReason_clearedByManualLogoutAndNextLogin() = runTest {
        val repository = RemoteAuthRepository(FakeAuthRemoteDataSource().apply { refreshFailure = true }, InMemoryAuthSessionStore(initialSession()))
        repository.refreshAccessToken("expired")
        assertEquals(SessionEndReason.Revoked, repository.sessionEndReason.value)
        repository.login("tester", "password1")
        assertNull(repository.sessionEndReason.value)

        repository.endSession(SessionEndReason.Banned)
        assertNull(repository.session.value)
        assertEquals(SessionEndReason.Banned, repository.sessionEndReason.value)
        repository.endSession(SessionEndReason.Revoked) // 已无会话：不覆盖原因
        assertEquals(SessionEndReason.Banned, repository.sessionEndReason.value)
        repository.logout()
        assertNull(repository.sessionEndReason.value)
    }

    @Test
    fun updateProfile_savesUpdatedUserWithoutReplacingTokens() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester", nickname = "旧昵称")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val updated = repository.updateProfile("  新昵称  ")

            assertEquals("新昵称", remote.updatedNickname)
            assertEquals("新昵称", updated.user.displayName)
            assertEquals(initial.tokens, updated.tokens)
            assertEquals(updated, store.session.value)
        }

    @Test
    fun updateAvatar_savesReloadedUserWithoutReplacingTokens() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val updated = repository.updateAvatar(byteArrayOf(1, 2, 3), "image/png")

            assertEquals("avatars/user-1/a.png", updated.user.avatarObjectKey)
            assertEquals(initial.tokens, updated.tokens)
            assertEquals(updated, store.session.value)
        }

    @Test
    fun changePassword_usesAccessTokenWithoutReplacingSession() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            repository.changePassword("password1", "newpass2")

            assertEquals(Triple("token", "password1", "newpass2"), remote.passwordChange)
            assertEquals(initial, store.session.value)
        }

    @Test
    fun deactivate_usesSessionTokenWithoutClearingSession() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val message = repository.deactivateAccount()

            assertEquals("Account deactivated", message)
            assertEquals("token", remote.deactivateToken)
            assertEquals(initial, store.session.value)
        }

    @Test
    fun deactivate_requiresLogin() =
        runTest {
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource(), InMemoryAuthSessionStore())

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.deactivateAccount() }
                }

            assertEquals("登录状态已过期", error.message)
        }

    @Test
    fun listAuthDevices_usesSessionTokenAndMapsDevices() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val devices = repository.listAuthDevices()

            assertEquals("token", remote.listDevicesToken)
            assertEquals(2, devices.size)
            assertEquals("d1", devices[0].deviceId)
            assertTrue(devices[0].isCurrent)
            assertEquals("unknown", devices[1].deviceName)
        }

    @Test
    fun listAuthDevices_requiresLogin() =
        runTest {
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource(), InMemoryAuthSessionStore())

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.listAuthDevices() }
                }

            assertEquals("登录状态已过期", error.message)
        }

    @Test
    fun revokeAuthDevice_usesSessionToken() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            repository.revokeAuthDevice("device-old")

            assertEquals("token" to "device-old", remote.revokedDevice)
        }

    @Test
    fun revokeAuthDevice_requiresLogin() =
        runTest {
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource(), InMemoryAuthSessionStore())

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.revokeAuthDevice("device-old") }
                }

            assertEquals("登录状态已过期", error.message)
        }

    @Test
    fun loginHistory_usesSessionTokenAndUserId() =
        runTest {
            val initial = BackendAuthSession("token", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
            val remote = FakeAuthRemoteDataSource()
            val store = InMemoryAuthSessionStore(initial)
            val repository = RemoteAuthRepository(remote, store)

            val records = repository.loginHistory()

            assertEquals("token" to "user-1", remote.loginHistoryCall)
            assertEquals("Pixel 8 Pro", records.single().deviceName)
        }

    @Test
    fun loginHistory_requiresLogin() =
        runTest {
            val repository = RemoteAuthRepository(FakeAuthRemoteDataSource(), InMemoryAuthSessionStore())

            val error =
                assertThrows(IllegalStateException::class.java) {
                    kotlinx.coroutines.runBlocking { repository.loginHistory() }
                }

            assertEquals("登录状态已过期", error.message)
        }

    @Test
    fun login_rejectsEmailAccountBeforeNetwork() =
        runTest {
            val remote = FakeAuthRemoteDataSource()
            val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore())

            val error = runCatching { repository.login("tester@example.com", "password1") }.exceptionOrNull()

            assertTrue(error is IllegalArgumentException)
            assertEquals(emptyList<Pair<String, String>>(), remote.loginCalls)
        }

    @Test
    fun login_rejectsWeakPasswordBeforeNetwork() =
        runTest {
            val remote = FakeAuthRemoteDataSource()
            val repository = RemoteAuthRepository(remote, InMemoryAuthSessionStore())

            val error = runCatching { repository.login("tester", "123") }.exceptionOrNull()

            assertTrue(error is IllegalArgumentException)
            assertEquals(emptyList<Pair<String, String>>(), remote.loginCalls)
        }

    private data class RegisterCall(val username: String, val password: String, val nickname: String)

    private class FakeAuthRemoteDataSource : AuthRemoteDataSource {
        val registerCalls = mutableListOf<RegisterCall>()
        val loginCalls = mutableListOf<Pair<String, String>>()
        var meFailure = false
        var refreshFailure = false
        var updatedNickname: String? = null
        var passwordChange: Triple<String, String, String>? = null
        var deactivateToken: String? = null
        var listDevicesToken: String? = null
        var revokedDevice: Pair<String, String>? = null
        var loginHistoryCall: Pair<String, String>? = null
        var meError: Exception? = null
        var refreshError: Exception? = null
        var meGate: CompletableDeferred<Unit>? = null
        var refreshGate: CompletableDeferred<Unit>? = null
        var refreshCalls = 0

        override suspend fun register(username: String, password: String, nickname: String): BackendAuthUser {
            registerCalls += RegisterCall(username, password, nickname)
            return BackendAuthUser(id = "user-$username", username = username, nickname = nickname)
        }

        override suspend fun login(username: String, password: String): BackendAuthSession {
            loginCalls += username to password
            return BackendAuthSession(
                token = "token-$username",
                refreshToken = "refresh-$username",
                user = BackendAuthUser(id = "user-$username", username = username, nickname = username),
            )
        }

        override suspend fun me(token: String): BackendAuthUser {
            meGate?.await()
            meError?.let { throw it }
            if (meFailure) throw NetworkFailure(statusCode = 401, message = "expired")
            return BackendAuthUser(id = "user-1", username = "tester")
        }

        override suspend fun refresh(refreshToken: String): BackendAuthSession {
            ++refreshCalls
            refreshGate?.await()
            refreshError?.let { throw it }
            if (refreshFailure) throw NetworkFailure(statusCode = 401, message = "refresh failed")
            return BackendAuthSession(
                token = "token-refreshed",
                refreshToken = refreshToken,
                user = BackendAuthUser(id = "user-1", username = "tester"),
            )
        }

        override suspend fun updateProfile(token: String, nickname: String): BackendAuthUser {
            updatedNickname = nickname
            return BackendAuthUser(id = "user-1", username = "tester", nickname = nickname)
        }

        override suspend fun updateAvatar(token: String, bytes: ByteArray, contentType: String): BackendAuthUser =
            BackendAuthUser(id = "user-1", username = "tester", avatarObjectKey = "avatars/user-1/a.png")

        override suspend fun changePassword(token: String, currentPassword: String, newPassword: String) {
            passwordChange = Triple(token, currentPassword, newPassword)
        }

        override suspend fun deactivate(token: String): String {
            deactivateToken = token
            return "Account deactivated"
        }

        override suspend fun listAuthDevices(token: String): List<BackendAuthDevice> {
            listDevicesToken = token
            return listOf(
                BackendAuthDevice(
                    deviceId = "d1",
                    deviceName = "Pixel 8 Pro",
                    platform = "android",
                    lastSeenAt = "2026-08-10T08:00:00Z",
                    createdAt = "2026-08-10T08:00:00Z",
                    isCurrent = true,
                ),
                BackendAuthDevice(
                    deviceId = "d2",
                    deviceName = "",
                    platform = "unknown",
                    lastSeenAt = "2026-08-10T07:00:00Z",
                    createdAt = "2026-08-10T07:00:00Z",
                    isCurrent = false,
                ),
            )
        }

        override suspend fun revokeAuthDevice(token: String, deviceId: String) {
            revokedDevice = token to deviceId
        }

        override suspend fun loginHistory(token: String, userId: String): List<BackendLoginHistoryRecord> {
            loginHistoryCall = token to userId
            return listOf(
                BackendLoginHistoryRecord(
                    id = "log-1",
                    userId = userId,
                    ipAddress = "203.0.113.10",
                    loginMethod = "password",
                    loginAt = "2026-08-10T08:00:00Z",
                    success = true,
                    deviceInfo =
                        buildJsonObject {
                            put("platform", "android")
                            put("device_name", "Pixel 8 Pro")
                        },
                ),
            )
        }
    }
}
