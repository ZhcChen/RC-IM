package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.SessionEndReason
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class RealtimeAuthBridgeTest {
    @Test
    fun refresh_mapsRepositoryOutcomes() =
        runTest {
            val repository = FakeAuthRepository(session("old"))
            val bridge = RealtimeAuthBridge(repository)

            repository.next = { "new" }
            assertEquals(AccessTokenRefreshResult.Refreshed("new"), bridge.refresh("old"))
            assertEquals(listOf("old"), repository.refreshCalls)

            repository.next = { null } // 仓储判定刷新令牌被拒（已清会话）或会话不存在
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            repository.next = { " " }
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 401, message = "expired") }
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 403, message = "banned", code = 40301) }
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            // 011 T044：404 / 40401、40410（账号已删除）不再当暂时失败。
            repository.next = { throw NetworkFailure(statusCode = 404, message = "deleted", code = 40401) }
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            // 审查 #2：网关 / WAF 的裸 403、404（无业务码）按暂时失败，不结束会话。
            repository.next = { throw NetworkFailure(statusCode = 403, message = "<html>Forbidden</html>") }
            assertEquals(AccessTokenRefreshResult.Failed, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 404, message = "<html>Not Found</html>") }
            assertEquals(AccessTokenRefreshResult.Failed, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 400, message = "deleted", code = 40410) }
            assertEquals(AccessTokenRefreshResult.Rejected, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 429, message = "slow down") }
            assertEquals(AccessTokenRefreshResult.Failed, bridge.refresh("old"))
            repository.next = { throw NetworkFailure(statusCode = 503, message = "busy") }
            assertEquals(AccessTokenRefreshResult.Failed, bridge.refresh("old"))
            repository.next = { throw java.io.IOException("offline") }
            assertEquals(AccessTokenRefreshResult.Failed, bridge.refresh("old"))
        }

    @Test
    fun endSessionIfCurrent_logsOutOnlyMatchingSession() =
        runTest {
            val repository = FakeAuthRepository(session("current"))
            val bridge = RealtimeAuthBridge(repository)

            bridge.endSessionIfCurrent("stale") // 会话已换成别的令牌：不动
            assertEquals("current", repository.session.value?.tokens?.accessToken)
            assertEquals(0, repository.logoutCount)

            bridge.endSessionIfCurrent("current")
            assertNull(repository.session.value)
            assertEquals(1, repository.logoutCount)
            // 带原因结束（登录页显示“登录已失效”），不是静默登出。
            assertEquals(listOf(SessionEndReason.Revoked), repository.endReasons)

            bridge.endSessionIfCurrent("current") // 已无会话：不重复登出
            assertEquals(1, repository.logoutCount)
        }

    private fun session(token: String) =
        AuthSession(
            user = AuthUser(id = "u1", accountName = "a", displayName = "A"),
            tokens = TokenPair(accessToken = token, refreshToken = "refresh"),
        )

    private class FakeAuthRepository(initial: AuthSession?) : AuthRepository {
        private val state = MutableStateFlow(initial)
        override val session: StateFlow<AuthSession?> = state
        var next: suspend () -> String? = { null }
        val refreshCalls = mutableListOf<String>()
        var logoutCount = 0

        override suspend fun login(accountName: String, password: String): AuthSession = error("unused")

        override suspend fun register(accountName: String, password: String, nickname: String): AuthSession = error("unused")

        override suspend fun refreshAccessToken(staleToken: String, accountDeletedHint: Boolean): String? {
            refreshCalls += staleToken
            return next()
        }

        val endReasons = mutableListOf<SessionEndReason>()

        override suspend fun endSession(reason: SessionEndReason) {
            endReasons += reason
            logoutCount += 1
            state.value = null
        }

        override suspend fun logout() {
            logoutCount += 1
            state.value = null
        }
    }
}
