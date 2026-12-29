package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextInput
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.auth.AuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.BackendAuthSession
import com.redcode.im.androidapp.data.auth.BackendAuthUser
import com.redcode.im.androidapp.data.auth.InMemoryAuthSessionStore
import com.redcode.im.androidapp.data.auth.RemoteAuthRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.feature.auth.AuthScreen
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppLocalization
import com.redcode.im.androidapp.ui.theme.RedCodeTheme
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertNull
import org.junit.Rule
import org.junit.Test

/**
 * 011 T044：刷新被拒按原因退出后，登录页顶部显示一行原因（真实 [RemoteAuthRepository] + 真实登录页）；
 * 再次提交登录时收起。服务端由假数据源代替（刷新返回 401 / 403 / 404），不触网。
 */
class AuthSessionEndUiTest {
    @get:Rule val composeRule = createComposeRule()

    private class RejectingRemote(private val refreshFailure: NetworkFailure) : AuthRemoteDataSource {
        override suspend fun register(username: String, password: String, nickname: String): BackendAuthUser = error("unused")

        override suspend fun login(username: String, password: String): BackendAuthSession =
            throw NetworkFailure(statusCode = 401, message = "Unauthorized", code = 40004)

        override suspend fun me(token: String): BackendAuthUser = throw NetworkFailure(statusCode = 401, message = "expired", code = 40003)

        override suspend fun refresh(refreshToken: String): BackendAuthSession = throw refreshFailure
    }

    private fun scenario(failure: NetworkFailure, expected: String, evidence: String) {
        val stored = BackendAuthSession("expired", "refresh", BackendAuthUser("user-1", username = "tester")).toDomain()
        val repository = RemoteAuthRepository(RejectingRemote(failure), InMemoryAuthSessionStore(stored))
        val viewModel = AuthViewModel(repository, InMemoryUserPreferenceStore(initialAcceptedTerms = true))
        composeRule.setContent {
            RedCodeTheme {
                AppLocalization(AppLanguage.SimplifiedChinese) { AuthScreen(viewModel, {}) }
            }
        }
        // 已登录会话的访问令牌 401 → 刷新被拒 → 仓储按原因结束会话（REST / WS 共用这条路径）。
        runBlocking { assertNull(repository.refreshAccessToken("expired")) }
        composeRule.waitUntil(5_000) { viewModel.uiState.value.sessionEndReason != null }
        composeRule.onNodeWithTag("auth-session-end-notice").assertIsDisplayed()
        composeRule.onNodeWithText(expected, substring = true).assertIsDisplayed()
        captureUiAlignmentEvidence(evidence)
        // 再次提交登录：原因收起，换成本次请求的结果。
        composeRule.onNodeWithTag("account-input").performScrollTo().performTextInput("tester")
        composeRule.onNodeWithTag("password-input").performScrollTo().performTextInput("Password123")
        composeRule.onNodeWithTag("auth-submit").performScrollTo().performClick()
        composeRule.waitUntil(5_000) { viewModel.uiState.value.errorMessage != null }
        composeRule.onNodeWithTag("auth-session-end-notice").assertDoesNotExist()
        composeRule.onNodeWithTag("auth-error").assertIsDisplayed()
    }

    @Test
    fun refresh401_showsSessionRevoked() =
        scenario(NetworkFailure(statusCode = 401, message = "refresh expired", code = 40002), "登录已失效：账号可能已在其他设备登录", "t044-session-revoked")

    @Test
    fun refresh403_showsBanned() =
        scenario(NetworkFailure(statusCode = 403, message = "La cuenta ha sido bloqueada", code = 40301), "账号已被封禁：已退出登录", "t044-session-banned")

    @Test
    fun refresh404_showsAccountDeleted() =
        scenario(NetworkFailure(statusCode = 404, message = "deleted", code = 40410), "账号已删除：该账号不存在或已被删除", "t044-session-deleted")
}
