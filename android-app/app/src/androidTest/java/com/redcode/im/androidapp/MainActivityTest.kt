package com.redcode.im.androidapp

import android.os.Build
import android.util.Base64
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.hasAnyAncestor
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isDialog
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performImeAction
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextClearance
import androidx.compose.ui.test.performTextInput
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.auth.AccountRegistrationRequest
import com.redcode.im.androidapp.data.auth.AccountLoginRequest
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.AuthAPIEndpoint
import com.redcode.im.androidapp.data.auth.BackendAuthUser
import com.redcode.im.androidapp.data.auth.BackendAuthSession
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.RemoteAuthRepository
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.blocked.HttpBlockedRemoteDataSource
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendUnreadCount
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.rooms.CreateGroupRoomRequest
import com.redcode.im.androidapp.data.rooms.CreateRoomResponse
import com.redcode.im.androidapp.data.rooms.RoomAPIEndpoint
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeout
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Before
import org.junit.After
import org.junit.Test

class MainActivityTest {
    @get:Rule
    val composeRule = createAndroidComposeRule<MainActivity>()

    private var originalLanguage: com.redcode.im.androidapp.core.model.AppLanguage? = null

    @Before
    fun useChineseFixtureLabels() {
        val store = com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore(
            InstrumentationRegistry.getInstrumentation().targetContext,
        )
        runBlocking {
            originalLanguage = store.appLanguage.first()
            store.setAppLanguage(com.redcode.im.androidapp.core.model.AppLanguage.SimplifiedChinese)
        }
        composeRule.activityRule.scenario.recreate()
        composeRule.waitForIdle()
    }

    @After
    fun restoreFixtureLanguage() {
        val language = originalLanguage ?: return
        runBlocking {
            com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore(
                InstrumentationRegistry.getInstrumentation().targetContext,
            ).setAppLanguage(language)
        }
    }

    @Test
    fun registerRefreshesExpiredAccessAndClearsInvalidSession() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a2${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("A2 $deviceName")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val registered = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        runBlocking {
            SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).save(
                registered.copy(tokens = registered.tokens.copy(accessToken = "invalid-access-token")),
            )
        }
        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        val refreshed = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        assertNotEquals("invalid-access-token", refreshed.tokens.accessToken)

        runBlocking {
            SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).save(
                refreshed.copy(tokens = TokenPair(accessToken = "invalid-access-token", refreshToken = "invalid-refresh-token")),
            )
        }
        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("login-screen").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        assertNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
    }

    @Test
    fun updateProfileSynchronizesMineScreen() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3${deviceName}${System.currentTimeMillis().toString(36)}"
        val updatedNickname = "A3-$deviceName"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("初始昵称")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithText("我的").performClick()
        composeRule.onNodeWithTag("mine-profile").performClick()
        composeRule.onNodeWithTag("profile-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("profile-nickname").performTextClearance()
        composeRule.onNodeWithTag("profile-nickname").performTextInput(updatedNickname)
        composeRule.onNodeWithTag("profile-save").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithText("资料已保存").assertExists() }.isSuccess
        }
        composeRule.onNodeWithContentDescription("返回我的").performClick()
        composeRule.onNodeWithText(updatedNickname).assertIsDisplayed()
    }

    @Test
    fun avatarDirectUploadPersistsRustFsObjectKey() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3av${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("头像测试")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val store = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context))
        val repository =
            RemoteAuthRepository(
                remoteDataSource =
                    HttpAuthRemoteDataSource(
                        APIClient(
                            com.redcode.im.androidapp.core.config.RedCodeEnvironment(
                                apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                                wsUrl = BuildConfig.REDCODE_WS_URL,
                            ),
                        ),
                    ),
                sessionStore = store,
            )
        val png = Base64.decode(ONE_PIXEL_PNG_BASE64, Base64.DEFAULT)
        val updated = runBlocking { repository.updateAvatar(png, "image/png") }

        assertTrue(updated.user.avatarObjectKey?.startsWith("avatars/${updated.user.id}/") == true)
        assertEquals(updated.user.avatarObjectKey, SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value?.user?.avatarObjectKey)
    }

    @Test
    fun passwordChangeRejectsOldPasswordAndAllowsNewLogin() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3pw${deviceName}${System.currentTimeMillis().toString(36)}"
        val oldPassword = "password1"
        val newPassword = "newpass2"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("密码测试")
        composeRule.onNodeWithTag("password-input").performTextInput(oldPassword)
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput(oldPassword)
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val store = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context))
        val repository =
            RemoteAuthRepository(
                remoteDataSource =
                    HttpAuthRemoteDataSource(
                        APIClient(
                            com.redcode.im.androidapp.core.config.RedCodeEnvironment(
                                apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                                wsUrl = BuildConfig.REDCODE_WS_URL,
                            ),
                        ),
                    ),
                sessionStore = store,
            )

        runBlocking { repository.changePassword(oldPassword, newPassword) }
        runBlocking { repository.logout() }
        assertTrue(runCatching { runBlocking { repository.login(accountName, oldPassword) } }.isFailure)
        val session = runBlocking { repository.login(accountName, newPassword) }

        assertEquals(accountName, session.user.accountName)
        assertEquals(session, SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
    }

    @Test
    fun feedbackSubmitsToLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3fb${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("反馈验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-list").performScrollToNode(hasTestTag("settings-feedback"))
        composeRule.onNodeWithTag("settings-feedback").performClick()
        composeRule.onNodeWithTag("feedback-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("feedback-content").performTextInput("A3 体验反馈闭环真机验收：$deviceName")
        composeRule.onNodeWithTag("feedback-contact").performTextInput("android@example.com")
        composeRule.onNodeWithTag("feedback-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("feedback-success-icon").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("反馈已提交").assertIsDisplayed()
        composeRule.onNodeWithTag("feedback-continue").performClick()
        composeRule.onNodeWithTag("feedback-content").assertIsDisplayed()
    }

    @Test
    fun versionCheckShowsLiveApiResult() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3vr${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("版本验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-list").performScrollToNode(hasTestTag("settings-version"))
        composeRule.onNodeWithTag("settings-version").performClick()
        composeRule.onNodeWithTag("version-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            val latest =
                runCatching { composeRule.onNodeWithTag("version-state-latest").assertExists() }.isSuccess
            val update =
                runCatching { composeRule.onNodeWithTag("version-state-update").assertExists() }.isSuccess
            latest || update
        }
    }

    @Test
    fun deactivateAccountLiveApiClearsLocalSession() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3dc${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("注销验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-account").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-deactivate").performClick()
        composeRule.onNodeWithTag("deactivate-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("deactivate-confirmation").performTextInput("注销账号")
        composeRule.onNodeWithTag("deactivate-agreement").performClick()
        composeRule.onNodeWithTag("deactivate-submit").performClick()
        composeRule.onNodeWithText("确认注销").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("deactivate-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("注销申请已完成").assertIsDisplayed()

        composeRule.onNodeWithTag("deactivate-complete").performClick()
        composeRule.waitForIdle()
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val sessionCleared =
            runBlocking {
                SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value == null
            }
        assertTrue("注销完成后本地 session 未清理", sessionCleared)
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("login-screen").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        assertNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
    }

    @Test
    fun loginDevicesLiveApiListsCurrentDevice() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3ld${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("登录设备验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-account").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-login-devices").performClick()
        composeRule.onNodeWithTag("login-devices-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching {
                composeRule.onNodeWithText("台活跃设备", substring = true).assertExists()
            }.isSuccess
        }
        composeRule.onNodeWithText("台活跃设备", substring = true).assertIsDisplayed()
        composeRule.onNodeWithText("当前").assertIsDisplayed()
        composeRule.onNodeWithText("当前会话受 Android Keystore 保护", substring = true).assertIsDisplayed()
    }

    @Test
    fun loginHistoryLiveApiShowsRecords() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3lh${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("登录记录验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val session = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        runBlocking {
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            ).post<JsonObject, JsonObject>(
                endpoint = APIEndpoint(HTTPMethod.POST, "/activity/login"),
                body =
                    buildJsonObject {
                        put("user_id", session.user.id)
                        put("ip_address", "203.0.113.10")
                        put("login_method", "password")
                        put("success", true)
                        put(
                            "device_info",
                            buildJsonObject {
                                put("platform", "android")
                                put("device_name", Build.MODEL)
                            },
                        )
                    },
                bearerToken = session.tokens.accessToken,
            )
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-account").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-login-history").performClick()
        composeRule.onNodeWithTag("login-history-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("login-history-content").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText(Build.MODEL).assertIsDisplayed()
        composeRule.onNodeWithText("登录记录").assertIsDisplayed()
    }

    @Test
    fun blockedUsersLiveApiShowsContentAndUnblocks() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val suffix = System.currentTimeMillis().toString(36)
        val accountA = "a3blkA${deviceName}$suffix"
        val accountB = "a3blkB${deviceName}$suffix"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountA)
        composeRule.onNodeWithTag("nickname-input").performTextInput("黑名单验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val apiClient =
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            )
        val userB =
            runBlocking {
                apiClient.post<AccountRegistrationRequest, BackendAuthUser>(
                    endpoint = APIEndpoint(HTTPMethod.POST, "/auth/register"),
                    body = AccountRegistrationRequest(username = accountB, password = "password1", nickname = "黑名单验收用户"),
                )
            }
        val sessionA = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        val blockedDataSource = HttpBlockedRemoteDataSource(apiClient)
        runBlocking {
            blockedDataSource.blockUser(sessionA.tokens.accessToken, userB.id)
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-account").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("settings-blocked").performClick()
        composeRule.onNodeWithTag("blocked-users-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-content").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("黑名单验收用户").assertExists()
        composeRule.onNodeWithTag("blocked-username-${userB.id}").assertExists()

        composeRule.onNodeWithTag("unblock-${userB.id}").performClick()
        composeRule.onNodeWithTag("unblock-confirm-${userB.id}").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("blocked-users-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("已解除黑名单，对方可以重新向你发送好友申请。").assertIsDisplayed()
        composeRule.onNodeWithTag("blocked-user-${userB.id}").assertDoesNotExist()
    }

    @Test
    fun chatSettingsLiveSessionTogglesPreferencesAndClearsCache() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3cs${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("聊天偏好验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        val mentions = composeRule.onNodeWithTag("toggle-notification-mentions")
        mentions.performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { mentions.assertIsOff() }.isSuccess
        }
        mentions.performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { mentions.assertIsOn() }.isSuccess
        }

        composeRule.onNodeWithTag("settings-chat").performScrollTo().performClick()
        composeRule.onNodeWithTag("chat-settings-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-settings-auto-download").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-settings-auto-download").assertIsOn() }.isSuccess
        }

        composeRule.onNodeWithTag("chat-settings-clear-cache").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-settings-cache-message").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("缓存已清理").assertExists()
    }

    @Test
    fun logoutLiveSessionClearsLocalStateAndReturnsToLogin() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a3lo${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("退出清理验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("settings-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("settings-list").performScrollToNode(hasTestTag("logout"))
        composeRule.onNodeWithTag("logout").performClick()
        composeRule.onNodeWithTag("logout-confirmation").assertIsDisplayed()
        composeRule
            .onNode(hasText("退出登录") and hasAnyAncestor(hasTestTag("logout-confirmation")))
            .performClick()

        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("login-screen").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        val mediaDir = context.cacheDir.resolve("redcode-media")
        assertTrue(mediaDir.walkTopDown().filter { it.isFile }.toList().isEmpty())
    }

    @Test
    fun contactRequestAcceptProfileRemarkAndDeleteLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val suffix = System.currentTimeMillis().toString(36)
        val accountA = "a4ctA${deviceName}$suffix"
        val accountB = "a4ctB${deviceName}$suffix"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountA)
        composeRule.onNodeWithTag("nickname-input").performTextInput("A4 联系人验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val apiClient =
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            )
        val userB =
            runBlocking {
                apiClient.post<AccountRegistrationRequest, BackendAuthUser>(
                    endpoint = AuthAPIEndpoint.register,
                    body = AccountRegistrationRequest(username = accountB, password = "password1", nickname = "A4 联系人验收用户"),
                )
            }

        composeRule.onNodeWithText("联系人").performClick()
        composeRule.onNodeWithTag("contacts-add").performClick()
        val requestMessage = "A4 联系人验证留言"
        composeRule.onNodeWithTag("contact-search").performTextInput(accountB)
        composeRule.onNodeWithTag("contact-search").performImeAction()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("send-friend-request-${userB.id}").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("add-friend-message").performTextInput(requestMessage)
        composeRule.onNodeWithTag("send-friend-request-${userB.id}").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("send-friend-request-${userB.id}").assertIsNotEnabled() }.isSuccess
        }

        val friendDataSource = HttpFriendRemoteDataSource(apiClient)
        runBlocking {
            val sessionB =
                apiClient.post<AccountLoginRequest, BackendAuthSession>(
                    endpoint = AuthAPIEndpoint.login,
                    body = AccountLoginRequest(username = accountB, password = "password1"),
                )
            val incoming =
                friendDataSource.fetchFriendRequests(
                    direction = "incoming",
                    status = "pending",
                    token = sessionB.token,
                )
            assertEquals(requestMessage, incoming.first().message)
            friendDataSource.respondFriendRequest(
                requestId = incoming.first().id,
                accept = true,
                token = sessionB.token,
            )
        }

        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("联系人").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("contact-row-${userB.id}").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("contact-row-${userB.id}").performClick()
        composeRule.onNodeWithTag("contact-profile-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching {
                composeRule.onNode(hasText("A4 联系人验收用户") and hasAnyAncestor(hasTestTag("contact-profile-screen"))).assertExists()
            }.isSuccess
        }
        composeRule.onNode(hasText("A4 联系人验收用户") and hasAnyAncestor(hasTestTag("contact-profile-screen"))).assertIsDisplayed()

        composeRule.onNodeWithTag("contact-profile-remark").performClick()
        composeRule.onNodeWithTag("contact-remark-input").performTextInput("A4好友备注")
        composeRule.onNodeWithTag("contact-remark-save").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching {
                composeRule.onNodeWithTag("contact-profile-remark").assertTextContains("A4好友备注")
            }.isSuccess
        }
        composeRule.onNodeWithTag("contact-profile-remark").assertTextContains("A4好友备注").assertIsDisplayed()

        composeRule.onNodeWithTag("contact-profile-delete").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithText("删除 A4 联系人验收用户？").assertExists() }.isSuccess
        }
        composeRule.onNode(hasText("删除好友") and hasAnyAncestor(isDialog())).performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("contacts-screen").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("contact-row-${userB.id}").assertDoesNotExist()
    }

    @Test
    fun groupChatSendFavoriteReadAndClearLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val suffix = System.currentTimeMillis().toString(36)
        val accountA = "a4grA${deviceName}$suffix"
        val accountB = "a4grB${deviceName}$suffix"
        val groupName = "A4 群聊验收 $deviceName"
        val messageText = "A4 群聊消息 live"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountA)
        composeRule.onNodeWithTag("nickname-input").performTextInput("A4 群聊验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val apiClient =
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            )
        val userB =
            runBlocking {
                apiClient.post<AccountRegistrationRequest, BackendAuthUser>(
                    endpoint = AuthAPIEndpoint.register,
                    body = AccountRegistrationRequest(username = accountB, password = "password1", nickname = "A4 群聊成员"),
                )
            }
        val friendDataSource = HttpFriendRemoteDataSource(apiClient)
        runBlocking {
            val sessionA = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
            friendDataSource.sendFriendRequest(
                targetUserId = userB.id,
                message = null,
                token = sessionA.tokens.accessToken,
            )
            val sessionB =
                apiClient.post<AccountLoginRequest, BackendAuthSession>(
                    endpoint = AuthAPIEndpoint.login,
                    body = AccountLoginRequest(username = accountB, password = "password1"),
                )
            val incoming =
                friendDataSource.fetchFriendRequests(
                    direction = "incoming",
                    status = "pending",
                    token = sessionB.token,
                )
            friendDataSource.respondFriendRequest(
                requestId = incoming.first().id,
                accept = true,
                token = sessionB.token,
            )
        }

        val sessionA = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        val room =
            runBlocking {
                apiClient
                    .post<CreateGroupRoomRequest, CreateRoomResponse>(
                        RoomAPIEndpoint.createRoom,
                        CreateGroupRoomRequest(
                            name = groupName,
                            description = "A4 验收群",
                            memberIds = listOf(userB.id),
                        ),
                        bearerToken = sessionA.tokens.accessToken,
                    ).room
            }
        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("联系人").performClick()
        composeRule.onNodeWithTag("contacts-groups").performClick()
        composeRule.onNodeWithTag("groups-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("groups-loading").assertDoesNotExist() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("open-group-chat-${room.id}").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("open-group-chat-${room.id}").performClick()
        composeRule.onNodeWithTag("chat-detail").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("message-input").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("message-input").performClick()
        composeRule.onNodeWithTag("message-input").performTextInput(messageText)
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("message-input").assertTextContains(messageText) }.isSuccess
        }
        composeRule.onNodeWithTag("send-message").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("message-input").assertTextContains(messageText) }.isFailure
        }
        composeRule.waitUntil(timeoutMillis = 15_000) {
            composeRule
                .onAllNodesWithText(messageText, substring = true)
                .fetchSemanticsNodes()
                .isNotEmpty()
        }

        val message =
            runBlocking {
                apiClient
                    .get<List<BackendChatMessage>>(
                        ChatAPIEndpoint.messages(room.id),
                        bearerToken = sessionA.tokens.accessToken,
                    ).first { it.content == messageText }
            }
        composeRule.onNodeWithTag("message-actions-${message.id}").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("message-action-sheet").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("favorite-message-${message.id}").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("message-action-sheet").assertDoesNotExist() }.isSuccess
        }
        composeRule.onNodeWithTag("message-actions-${message.id}").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("message-action-sheet").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("取消收藏").assertExists()
        composeRule.onNode(hasTestTag("message-reads-${message.id}") and hasAnyAncestor(hasTestTag("message-action-sheet"))).performClick()
        composeRule.onNodeWithTag("message-reads-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("reads-tab-read").assertExists() }.isSuccess
        }
        composeRule.onNodeWithContentDescription("返回聊天").performClick()
        composeRule.onNodeWithTag("chat-detail").assertIsDisplayed()
        composeRule.onNodeWithTag("chat-actions-more").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-conversation-detail").assertExists() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("clear-history-action").assertIsEnabled() }.isSuccess
        }
        composeRule.onNodeWithTag("clear-history-action").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("clear-history-confirm").assertIsDisplayed() }.isSuccess
        }
        composeRule.onNode(hasText("清空聊天记录") and hasAnyAncestor(isDialog())).assertIsDisplayed()
        composeRule.onNodeWithTag("clear-history-confirm").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("clear-history-confirm").assertDoesNotExist() }.isSuccess
        }
        val remainingMessages: List<BackendChatMessage> =
            runBlocking {
                withTimeout(15_000) {
                    while (true) {
                        val remaining =
                            apiClient
                                .get<List<BackendChatMessage>>(
                                    ChatAPIEndpoint.messages(room.id),
                                    bearerToken = sessionA.tokens.accessToken,
                                ).filter { it.content == messageText && !it.isDeleted }
                        if (remaining.isEmpty()) break
                        delay(1_000)
                    }
                    emptyList()
                }
            }
        assertTrue("清空后服务端不应残留未删除消息", remainingMessages.isEmpty())
        composeRule.waitUntil(timeoutMillis = 15_000) {
            composeRule
                .onAllNodesWithText(messageText, substring = true)
                .fetchSemanticsNodes()
                .isEmpty()
        }
    }

    @Test
    fun favoritesAndGlobalSearchLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a4fav${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("A4 收藏搜索验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithTag("chat-search").performClick()
        composeRule.onNodeWithTag("global-search-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("global-search-input").performTextInput("不存在的 A4 关键词")
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("global-search-empty").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("global-search-empty").assertIsDisplayed()
        composeRule.onNodeWithContentDescription("返回聊天").performClick()
        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()

        composeRule.onNodeWithText("我的").performClick()
        composeRule.onNodeWithTag("mine-favorites").performClick()
        composeRule.onNodeWithTag("favorites-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("favorites-empty").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("favorites-empty").assertIsDisplayed()
    }

    @Test
    fun groupDirectoryAndStickerStoreLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val accountName = "a4stk${deviceName}${System.currentTimeMillis().toString(36)}"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountName)
        composeRule.onNodeWithTag("nickname-input").performTextInput("A4 群目录贴纸验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        composeRule.onNodeWithText("联系人").performClick()
        composeRule.onNodeWithTag("contacts-groups").performClick()
        composeRule.onNodeWithTag("groups-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("groups-loading").assertDoesNotExist() }.isSuccess
        }
        composeRule.onNodeWithTag("groups-back").performClick()
        composeRule.onNodeWithTag("contacts-screen").assertIsDisplayed()

        composeRule.onNodeWithTag("bottom-tab-Settings").performClick()
        composeRule.onNodeWithTag("settings-list").performScrollToNode(hasTestTag("settings-stickers"))
        composeRule.onNodeWithTag("settings-stickers").performClick()
        composeRule.onNodeWithTag("my-stickers-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("my-stickers-loading").assertDoesNotExist() }.isSuccess
        }
        composeRule.onNodeWithTag("my-stickers-store").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("sticker-store-screen").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("sticker-store-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("sticker-store-loading").assertDoesNotExist() }.isSuccess
        }
        composeRule.onNodeWithTag("sticker-store-error").assertDoesNotExist()
    }

    @Test
    fun unreadCountSyncsFromLiveApi() {
        val deviceName = Build.MODEL.lowercase().filter(Char::isLetterOrDigit).take(6).ifBlank { "device" }
        val suffix = System.currentTimeMillis().toString(36)
        val accountA = "a5unrA${deviceName}$suffix"
        val accountB = "a5unrB${deviceName}$suffix"
        val messageText = "未读数同步 live $suffix"
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(accountA)
        composeRule.onNodeWithTag("nickname-input").performTextInput("未读数验收")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput("password1")
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val apiClient =
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            )
        val userB =
            runBlocking {
                apiClient.post<AccountRegistrationRequest, BackendAuthUser>(
                    endpoint = AuthAPIEndpoint.register,
                    body = AccountRegistrationRequest(username = accountB, password = "password1", nickname = "未读数验收用户"),
                )
            }
        val friendDataSource = HttpFriendRemoteDataSource(apiClient)
        runBlocking {
            val sessionA = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
            friendDataSource.sendFriendRequest(
                targetUserId = userB.id,
                message = null,
                token = sessionA.tokens.accessToken,
            )
            val sessionB =
                apiClient.post<AccountLoginRequest, BackendAuthSession>(
                    endpoint = AuthAPIEndpoint.login,
                    body = AccountLoginRequest(username = accountB, password = "password1"),
                )
            val incoming =
                friendDataSource.fetchFriendRequests(
                    direction = "incoming",
                    status = "pending",
                    token = sessionB.token,
                )
            friendDataSource.respondFriendRequest(
                requestId = incoming.first().id,
                accept = true,
                token = sessionB.token,
            )
        }
        val sessionA = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        val roomId =
            runBlocking {
                friendDataSource.ensurePrivateChat(
                    friendUserId = userB.id,
                    token = sessionA.tokens.accessToken,
                ).roomId
            }
        runBlocking {
            val sessionB =
                apiClient.post<AccountLoginRequest, BackendAuthSession>(
                    endpoint = AuthAPIEndpoint.login,
                    body = AccountLoginRequest(username = accountB, password = "password1"),
                )
            apiClient.post<JsonObject, JsonObject>(
                endpoint = ChatAPIEndpoint.sendMessage(roomId),
                body = buildJsonObject { put("content", messageText) },
                bearerToken = sessionB.token,
            )
        }

        val unreadFromAll =
            runBlocking {
                apiClient
                    .get<List<BackendUnreadCount>>(
                        ChatAPIEndpoint.unreadCounts,
                        bearerToken = sessionA.tokens.accessToken,
                    ).first { it.roomId == roomId }
            }
        val unreadFromRoom =
            runBlocking {
                apiClient.get<BackendUnreadCount>(
                    ChatAPIEndpoint.unreadCount(roomId),
                    bearerToken = sessionA.tokens.accessToken,
                )
            }
        assertTrue("专用未读接口未返回未读消息", unreadFromAll.unreadCount >= 1)
        assertEquals(unreadFromAll.unreadCount, unreadFromRoom.unreadCount)

        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("unread-badge-$roomId").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("unread-badge-$roomId").assertIsDisplayed()
    }

    @Test
    fun authRequiresAgreementAndShowsDocuments() {
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        ensureAgreementRejected()
        composeRule.onNodeWithTag("account-input").performTextInput("androidtester")
        composeRule.onNodeWithTag("password-input").performTextInput("password1")
        androidx.test.espresso.Espresso.closeSoftKeyboard()
        composeRule.onNodeWithTag("auth-submit").performScrollTo()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithText("请勾选并阅读《用户协议》和《隐私协议》").performScrollTo().assertIsDisplayed()

        composeRule.onNodeWithTag("user-agreement-link").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("legal-document-screen").assertIsDisplayed()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("document-content").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("document-content").assertIsDisplayed()
        composeRule.onNodeWithContentDescription("返回").performClick()
        composeRule.onNodeWithTag("privacy-policy-link").performScrollTo().performClick()
        composeRule.waitUntil(timeoutMillis = 15_000) {
            runCatching { composeRule.onNodeWithTag("document-content").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("legal-document-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("document-content").assertIsDisplayed()
        composeRule.onNodeWithContentDescription("返回").performClick()
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
    }

    private fun ensureAgreementAccepted() {
        androidx.test.espresso.Espresso.closeSoftKeyboard()
        val toggle = composeRule.onNodeWithTag("agreement-toggle")
        toggle.performScrollTo()
        runCatching { toggle.assertIsOn() }.onFailure {
            toggle.performClick()
            composeRule.waitUntil(timeoutMillis = 5_000) { runCatching { toggle.assertIsOn() }.isSuccess }
            toggle.assertIsOn()
        }
        composeRule.onNodeWithTag("auth-submit").performScrollTo()
    }

    private fun ensureAgreementRejected() {
        val toggle = composeRule.onNodeWithTag("agreement-toggle")
        runCatching { toggle.assertIsOff() }.onFailure {
            toggle.performClick()
            composeRule.waitForIdle()
            toggle.assertIsOff()
        }
    }

    private companion object {
        const val ONE_PIXEL_PNG_BASE64 =
            "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="
    }
}
