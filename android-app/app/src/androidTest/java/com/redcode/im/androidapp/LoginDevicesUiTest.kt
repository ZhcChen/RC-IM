package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.v4.V4LoginDevicesPage
import com.redcode.im.androidapp.feature.settings.LoginDevicesViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.runBlocking
import org.junit.Rule
import org.junit.Test

class LoginDevicesUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun loginDevicesShowsCurrentAndRevocableDevices() {
        val repository = InMemoryAuthRepository().apply {
            runBlocking { register("tester", "password1", "Tester") }
        }
        val viewModel = LoginDevicesViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4LoginDevicesPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-devices-summary").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("1 台活跃设备").assertIsDisplayed()
        composeRule.onNodeWithText("当前").assertIsDisplayed()
        composeRule.onAllNodes(androidx.compose.ui.test.hasTestTag("auth-device-revoke-device-current"))
            .assertCountEquals(0)
    }

    @Test
    fun revokeRemovesNonCurrentDeviceAfterConfirmation() {
        val repository =
            InMemoryAuthRepository(
                initialAuthDevices =
                    mapOf(
                        "tester" to
                            listOf(
                                AuthDevice(
                                    deviceId = "device-current",
                                    deviceName = "Pixel 8 Pro",
                                    platform = "android",
                                    lastSeenAt = "2026-08-10T08:00:00Z",
                                    createdAt = "2026-08-10T08:00:00Z",
                                    isCurrent = true,
                                ),
                                AuthDevice(
                                    deviceId = "device-old",
                                    deviceName = "Mi MIX 2S",
                                    platform = "android",
                                    lastSeenAt = "2026-08-10T07:00:00Z",
                                    createdAt = "2026-08-10T07:00:00Z",
                                ),
                            ),
                    ),
            ).apply { runBlocking { register("tester", "password1", "Tester") } }
        val viewModel = LoginDevicesViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4LoginDevicesPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("auth-device-device-old").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("2 台活跃设备").assertIsDisplayed()
        composeRule.onNodeWithTag("auth-device-revoke-device-old").performClick()
        composeRule.onNodeWithTag("login-devices-confirmation-dialog").assertIsDisplayed()
        composeRule.onNodeWithText("撤销这台设备？").assertIsDisplayed()
        composeRule.onNodeWithText("撤销登录").performClick()

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-devices-success").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("设备已撤销，对应登录会话已失效。").assertIsDisplayed()
        composeRule.onNodeWithTag("auth-device-device-old").assertDoesNotExist()
        composeRule.onNodeWithText("1 台活跃设备").assertIsDisplayed()
    }

    @Test
    fun revokeFailureKeepsListAndShowsError() {
        val repository =
            object : AuthRepository {
                private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
                override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

                override suspend fun login(accountName: String, password: String) = error("不应调用")

                override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

                override suspend fun logout() {
                    _session.value = null
                }

                override suspend fun listAuthDevices(): List<AuthDevice> =
                    listOf(
                        AuthDevice(
                            deviceId = "device-current",
                            deviceName = "Pixel 8 Pro",
                            platform = "android",
                            lastSeenAt = "2026-08-10T08:00:00Z",
                            createdAt = "2026-08-10T08:00:00Z",
                            isCurrent = true,
                        ),
                        AuthDevice(
                            deviceId = "device-old",
                            deviceName = "Mi MIX 2S",
                            platform = "android",
                            lastSeenAt = "2026-08-10T07:00:00Z",
                            createdAt = "2026-08-10T07:00:00Z",
                        ),
                    )

                override suspend fun revokeAuthDevice(deviceId: String) {
                    throw IllegalArgumentException("设备不存在或已撤销")
                }
            }
        val viewModel = LoginDevicesViewModel(repository)

        composeRule.setContent {
            RedCodeTheme {
                V4LoginDevicesPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("auth-device-device-old").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("auth-device-revoke-device-old").performClick()
        composeRule.onNodeWithText("撤销登录").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("login-devices-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("设备不存在或已撤销").assertIsDisplayed()
        composeRule.onNodeWithTag("auth-device-device-old").assertIsDisplayed()
    }

    @Test
    fun settingsOpensLoginDevicesPage() {

        composeRule.setContent {
            V4SettingsTestHost(V4SettingsTestDeps())
        }

        composeRule.onNodeWithTag("settings-account").performScrollTo().performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag("settings-login-devices"))
        composeRule.onNodeWithTag("settings-login-devices").assertIsDisplayed()
        composeRule.onNodeWithTag("settings-login-devices").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("login-devices-screen").assertIsDisplayed()
    }
}
