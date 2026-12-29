package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.core.model.AuthDevice
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AuthRepositoryTest {
    @Test
    fun register_createsSessionAndLoginReusesAccount() =
        runTest {
            val repository = InMemoryAuthRepository()

            val registered = repository.register("tester", "password1")
            assertEquals("tester", registered.user.accountName)
            assertEquals(registered, repository.session.value)

            repository.logout()
            assertNull(repository.session.value)

            val loggedIn = repository.login("tester", "password1")
            assertEquals("user-tester", loggedIn.user.id)
            assertEquals(loggedIn, repository.session.value)
        }

    @Test
    fun register_rejectsDuplicateAndEmailAccount() =
        runTest {
            val repository = InMemoryAuthRepository()
            repository.register("tester", "password1")

            assertTrue(runCatching { repository.register("tester", "password1") }.exceptionOrNull() is IllegalArgumentException)
            assertTrue(runCatching { repository.register("tester@example.com", "password1") }.exceptionOrNull() is IllegalArgumentException)
            assertTrue(runCatching { repository.register("tester2", "123") }.exceptionOrNull() is IllegalArgumentException)
        }

    @Test
    fun login_rejectsUnknownOrWrongPassword() =
        runTest {
            val repository = InMemoryAuthRepository()
            repository.register("tester", "password1")
            repository.logout()

            assertTrue(runCatching { repository.login("missing", "password1") }.exceptionOrNull() is IllegalArgumentException)
            assertTrue(runCatching { repository.login("tester", "password2") }.exceptionOrNull() is IllegalArgumentException)
        }

    @Test
    fun deactivate_removesAccountAndKeepsSessionUntilLogout() =
        runTest {
            val repository = InMemoryAuthRepository()
            repository.register("tester", "password1", "Tester")

            val message = repository.deactivateAccount()

            assertEquals("Account deactivated", message)
            assertTrue(repository.session.value != null)
            repository.logout()
            assertTrue(runCatching { repository.login("tester", "password1") }.exceptionOrNull() is IllegalArgumentException)
        }

    @Test
    fun listAuthDevices_returnsCurrentDeviceAfterRegister() =
        runTest {
            val repository = InMemoryAuthRepository()
            repository.register("tester", "password1", "Tester")

            val devices = repository.listAuthDevices()

            assertEquals(1, devices.size)
            assertTrue(devices.single().isCurrent)
            assertEquals("device-current", devices.single().deviceId)
        }

    @Test
    fun revokeAuthDevice_rejectsCurrentAndRevokesOther() =
        runTest {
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
                )
            repository.register("tester", "password1", "Tester")

            assertTrue(runCatching { repository.revokeAuthDevice("device-current") }.exceptionOrNull() is IllegalArgumentException)
            repository.revokeAuthDevice("device-old")
            val devices = repository.listAuthDevices()

            assertTrue(devices.single { it.deviceId == "device-old" }.revokedAt != null)
            assertTrue(devices.single { it.deviceId == "device-current" }.isCurrent)
        }

    @Test
    fun loginHistory_requiresSessionAndReturnsEmptyForInMemory() =
        runTest {
            val repository = InMemoryAuthRepository()

            assertTrue(runCatching { repository.loginHistory() }.exceptionOrNull() is IllegalStateException)

            repository.register("tester", "password1", "Tester")
            assertEquals(emptyList<com.redcode.im.androidapp.core.model.LoginHistoryRecord>(), repository.loginHistory())
        }
}
