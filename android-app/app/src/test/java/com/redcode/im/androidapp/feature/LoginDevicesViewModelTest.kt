package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.data.auth.AuthRepository
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.feature.settings.LoginDevicesViewModel
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class LoginDevicesViewModelTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun refresh_loadsDevices() =
        runTest {
            val repository = seededRepository()
            val viewModel = LoginDevicesViewModel(repository)

            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertFalse(state.isLoading)
            assertEquals(2, state.activeDevices.size)
            assertEquals("device-current", state.activeDevices.first().deviceId)
            assertTrue(state.activeDevices.first().isCurrent)
        }

    @Test
    fun refresh_failureExposesErrorAndRetryRecovers() =
        runTest {
            val repository = FailingAuthRepository("网络不可用", listOf(currentDevice()))
            val viewModel = LoginDevicesViewModel(repository)

            advanceUntilIdle()

            assertEquals("网络不可用", viewModel.uiState.value.errorMessage)

            repository.fail = false
            viewModel.refresh()
            advanceUntilIdle()

            assertNull(viewModel.uiState.value.errorMessage)
            assertEquals(1, viewModel.uiState.value.activeDevices.size)
        }

    @Test
    fun revoke_removesDeviceAndShowsSuccess() =
        runTest {
            val repository = seededRepository()
            val viewModel = LoginDevicesViewModel(repository)
            advanceUntilIdle()

            viewModel.revoke("device-old")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals("设备已撤销，对应登录会话已失效。", state.successMessage)
            assertNull(state.operatingDeviceId)
            assertEquals(listOf("device-current"), state.activeDevices.map { it.deviceId })
        }

    @Test
    fun revoke_failureKeepsDevicesAndShowsError() =
        runTest {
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
                        listOf(currentDevice(), oldDevice())

                    override suspend fun revokeAuthDevice(deviceId: String) {
                        throw IllegalArgumentException("设备不存在或已撤销")
                    }
                }
            val viewModel = LoginDevicesViewModel(repository)
            advanceUntilIdle()

            viewModel.revoke("device-old")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertEquals("设备不存在或已撤销", state.errorMessage)
            assertNull(state.operatingDeviceId)
            assertEquals(listOf("device-current", "device-old"), state.activeDevices.map { it.deviceId })
        }

    @Test
    fun revoke_ignoresCurrentDevice() =
        runTest {
            val repository = seededRepository()
            val viewModel = LoginDevicesViewModel(repository)
            advanceUntilIdle()

            viewModel.revoke("device-current")
            advanceUntilIdle()

            val state = viewModel.uiState.value
            assertNull(state.operatingDeviceId)
            assertNull(state.errorMessage)
            assertEquals(2, state.activeDevices.size)
        }

    private suspend fun seededRepository(): InMemoryAuthRepository =
        InMemoryAuthRepository(
            initialAuthDevices =
                mapOf(
                    "tester" to listOf(currentDevice(), oldDevice()),
                ),
        ).apply { register("tester", "password1", "Tester") }

    private fun currentDevice(): AuthDevice =
        AuthDevice(
            deviceId = "device-current",
            deviceName = "Pixel 8 Pro",
            platform = "android",
            lastSeenAt = "2026-08-10T08:00:00Z",
            createdAt = "2026-08-10T08:00:00Z",
            isCurrent = true,
        )

    private fun oldDevice(): AuthDevice =
        AuthDevice(
            deviceId = "device-old",
            deviceName = "Mi MIX 2S",
            platform = "android",
            lastSeenAt = "2026-08-10T07:00:00Z",
            createdAt = "2026-08-10T07:00:00Z",
        )

    private class FailingAuthRepository(
        private val failureMessage: String,
        private val devicesAfterRecovery: List<AuthDevice>,
    ) : AuthRepository {
        var fail = true
        private val _session = MutableStateFlow<com.redcode.im.androidapp.core.model.AuthSession?>(null)
        override val session: StateFlow<com.redcode.im.androidapp.core.model.AuthSession?> = _session

        override suspend fun login(accountName: String, password: String) = error("不应调用")

        override suspend fun register(accountName: String, password: String, nickname: String) = error("不应调用")

        override suspend fun logout() {
            _session.value = null
        }

        override suspend fun listAuthDevices(): List<AuthDevice> {
            if (fail) throw IllegalArgumentException(failureMessage)
            return devicesAfterRecovery
        }

        override suspend fun revokeAuthDevice(deviceId: String) = Unit
    }
}
