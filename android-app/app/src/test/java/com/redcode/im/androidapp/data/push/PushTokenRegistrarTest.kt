package com.redcode.im.androidapp.data.push

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

private class FakePushApi : PushDeviceApi {
    val registered = mutableListOf<Triple<String, String, String>>()
    val unregistered = mutableListOf<Pair<String, String>>()
    var failRegister: Throwable? = null
    var failUnregister: Throwable? = null
    var unregisterDelayMillis = 0L

    override suspend fun register(accessToken: String, deviceId: String, deviceToken: String) {
        failRegister?.let { throw it }
        registered += Triple(accessToken, deviceId, deviceToken)
    }

    override suspend fun unregister(accessToken: String, deviceId: String) {
        if (unregisterDelayMillis > 0) delay(unregisterDelayMillis)
        failUnregister?.let { throw it }
        unregistered += accessToken to deviceId
    }
}

private class FakeTokenProvider(
    override val isAvailable: Boolean = true,
    var token: String? = "tok-1",
) : PushTokenProvider {
    var deleted = 0
    var failDelete: Throwable? = null
    var fetchCount = 0

    override suspend fun fetchToken(): String? {
        fetchCount++
        return token
    }

    override suspend fun deleteToken() {
        failDelete?.let { throw it }
        deleted++
    }
}

class PushTokenRegistrarTest {
    private val api = FakePushApi()
    private val provider = FakeTokenProvider()
    private val store = InMemoryPushStateStore { "android-test-device" }
    private var now = 1_000L
    private val logs = mutableListOf<String>()
    private val registrar = PushTokenRegistrar(api, provider, store, clock = { now }, log = { m, _ -> logs += m })
    private val alice = PushSession("u-alice", "access-a")

    @Test
    fun loginRegistersTokenWithStableDeviceId() = runTest {
        assertEquals(PushSyncResult.Registered, registrar.sync(alice, true))
        assertEquals(listOf(Triple("access-a", "android-test-device", "tok-1")), api.registered)
        assertEquals("u-alice", store.registration()?.userId)
    }

    @Test
    fun repeatedSyncWithSameUserAndTokenDoesNotCallServerAgain() = runTest {
        registrar.sync(alice, true)
        assertEquals(PushSyncResult.AlreadyRegistered, registrar.sync(alice.copy(accessToken = "access-refreshed"), true))
        assertEquals(1, api.registered.size)
    }

    @Test
    fun registrationIsRefreshedAfterInterval() = runTest {
        registrar.sync(alice, true)
        now += PushTokenRegistrar.REFRESH_INTERVAL_MILLIS + 1
        assertEquals(PushSyncResult.Registered, registrar.sync(alice, true))
        assertEquals(2, api.registered.size)
    }

    @Test
    fun changedTokenOrChangedUserReRegisters() = runTest {
        registrar.sync(alice, true)
        provider.token = "tok-2"
        assertEquals(PushSyncResult.Registered, registrar.sync(alice, true))
        assertEquals(PushSyncResult.Registered, registrar.sync(PushSession("u-bob", "access-b"), true))
        assertEquals(listOf("tok-1", "tok-2", "tok-2"), api.registered.map { it.third })
        assertEquals("u-bob", store.registration()?.userId)
    }

    @Test
    fun failedRegisterIsReportedNotThrownAndRetriedLater() = runTest {
        api.failRegister = IllegalStateException("boom")
        assertEquals(PushSyncResult.Failed, registrar.sync(alice, true))
        assertNull(store.registration())
        api.failRegister = null
        assertEquals(PushSyncResult.Registered, registrar.sync(alice, true))
    }

    @Test
    fun missingTokenFails() = runTest {
        provider.token = null
        assertEquals(PushSyncResult.Failed, registrar.sync(alice, true))
        assertTrue(api.registered.isEmpty())
    }

    @Test
    fun disablingNotificationsUnregistersOnceAndKeepsDeviceId() = runTest {
        registrar.sync(alice, true)
        assertEquals(PushSyncResult.Unregistered, registrar.sync(alice, false))
        assertEquals(listOf("access-a" to "android-test-device"), api.unregistered)
        assertNull(store.registration())
        assertEquals(PushSyncResult.NothingToDo, registrar.sync(alice, false))
        assertEquals(1, api.unregistered.size)
        assertEquals(false, store.notificationsEnabled)
        assertEquals(0, provider.deleted)
        // 重新开启后再次登记
        assertEquals(PushSyncResult.Registered, registrar.sync(alice, true))
    }

    @Test
    fun failedUnregisterOnDisableKeepsRecordForRetry() = runTest {
        registrar.sync(alice, true)
        api.failUnregister = IllegalStateException("offline")
        assertEquals(PushSyncResult.Failed, registrar.sync(alice, false))
        assertTrue(store.registration() != null)
    }

    @Test
    fun noSessionAndUnavailableAreNoOps() = runTest {
        assertEquals(PushSyncResult.NoSession, registrar.sync(null, true))
        val unavailable = PushTokenRegistrar(api, FakeTokenProvider(isAvailable = false), store)
        assertEquals(PushSyncResult.Unavailable, unavailable.sync(alice, true))
        unavailable.unregisterForLogout(alice)
        assertEquals(PushSyncResult.Unavailable, unavailable.onNewToken("x", alice))
        assertTrue(api.registered.isEmpty() && api.unregistered.isEmpty())
    }

    @Test
    fun logoutUnregistersDeletesTokenAndClearsRecord() = runTest {
        registrar.sync(alice, true)
        registrar.unregisterForLogout(alice)
        assertEquals(1, api.unregistered.size)
        assertEquals(1, provider.deleted)
        assertNull(store.registration())
    }

    @Test
    fun logoutNeverThrowsWhenServerAndFirebaseFail() = runTest {
        registrar.sync(alice, true)
        api.failUnregister = java.io.IOException("offline")
        provider.failDelete = IllegalStateException("fcm")
        registrar.unregisterForLogout(alice)
        assertNull(store.registration())
        assertEquals(2, logs.size)
    }

    @Test
    fun logoutIsBoundedByTimeout() = runTest {
        registrar.sync(alice, true)
        api.unregisterDelayMillis = 60_000
        registrar.unregisterForLogout(alice, timeoutMillis = 100)
        assertNull(store.registration())
        assertTrue(logs.any { it.contains("超时") })
    }

    @Test
    fun logoutWithoutLocalRegistrationSkipsServerCall() = runTest {
        registrar.unregisterForLogout(alice)
        assertTrue(api.unregistered.isEmpty())
        assertEquals(1, provider.deleted)
    }

    @Test
    fun newTokenRegistersWhenLoggedInAndEnabled() = runTest {
        registrar.sync(alice, true)
        assertEquals(PushSyncResult.Registered, registrar.onNewToken("tok-new", alice))
        assertEquals("tok-new", api.registered.last().third)
        assertEquals("tok-new", store.registration()?.deviceToken)
    }

    @Test
    fun newTokenWithoutSessionOrWhenDisabledDropsRegistration() = runTest {
        registrar.sync(alice, true)
        assertEquals(PushSyncResult.NoSession, registrar.onNewToken("tok-new", null))
        assertNull(store.registration())
        registrar.sync(alice, false)
        assertEquals(PushSyncResult.NoSession, registrar.onNewToken("tok-newer", alice))
        assertEquals(1, api.registered.size)
    }

    @Test
    fun cancellationIsPropagated() = runTest {
        api.failRegister = CancellationException("cancel")
        var cancelled = false
        try {
            registrar.sync(alice, true)
        } catch (_: CancellationException) {
            cancelled = true
        }
        assertTrue(cancelled)
    }
}
