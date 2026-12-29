package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.settings.InMemoryGeneralSettingsCacheStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ContactsAndSettingsRepositoryTest {
    @Test
    fun contacts_searchAndUpsertAreDeterministic() =
        runTest {
            val repository = InMemoryContactsRepository()

            assertEquals(emptyList<Contact>(), repository.search(" "))
            assertEquals("alice", repository.search("ali").single().accountName)
            assertEquals("bob", repository.search("Bob").single().accountName)
            repository.addLocalContact(Contact("user-charlie", "charlie", "Charlie"))
            repository.addLocalContact(Contact("user-charlie", "charlie2", "Charlie B"))
            assertEquals("charlie2", repository.search("Charlie B").single().accountName)

            val contacts = repository.contacts.first()
            assertEquals(3, contacts.size)
            assertEquals("charlie2", contacts.single { it.userId == "user-charlie" }.accountName)
        }

    @Test
    fun contacts_friendRequestsAndPrivateChatAreDeterministic() =
        runTest {
            val repository = InMemoryContactsRepository()

            repository.sendFriendRequest(" user-charlie ", " hello ")
            repository.respondFriendRequest("request-mia", accept = true)
            val roomId = repository.ensurePrivateChat("user-mia")

            assertEquals(FriendRequestStatus.Pending, repository.outgoingRequests.value.single().status)
            assertEquals("hello", repository.outgoingRequests.value.single().message)
            assertEquals(FriendRequestStatus.Accepted, repository.incomingRequests.value.single().status)
            assertEquals("Mia", repository.contacts.first().single { it.userId == "user-mia" }.displayName)
            assertEquals("room-private-user-mia", roomId)
        }

    @Test
    fun settings_toggleNotificationPersistsInStateFlow() =
        runTest {
            val repository = InMemorySettingsRepository()
            assertTrue(repository.settings.value.notificationEnabled)

            repository.setNotificationEnabled(false)

            assertEquals(false, repository.settings.value.notificationEnabled)
            repository.setNotificationEnabled(true)
            assertEquals(true, repository.settings.value.notificationEnabled)
        }

    @Test
    fun settings_fetchDocumentReturnsConfiguredContent() =
        runTest {
            val repository =
                InMemorySettingsRepository(
                    mapOf(
                        SettingsDocumentKind.UserAgreement to DocumentContent("协议", "terms"),
                        SettingsDocumentKind.PrivacyPolicy to DocumentContent("隐私", "privacy"),
                    ),
                )

            assertEquals("terms", repository.fetchDocument(SettingsDocumentKind.UserAgreement).content)
            assertEquals("privacy", repository.fetchDocument(SettingsDocumentKind.PrivacyPolicy).content)
        }

    @Test
    fun remoteSettings_fetchDocumentUsesPublicSettingsEndpoint() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"title":"用户协议","content":"<p>terms</p>","updated_at":null}"""),
                )
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val document = repository.fetchDocument(SettingsDocumentKind.UserAgreement)

            assertEquals("用户协议", document.title)
            assertEquals("<p>terms</p>", document.content)
            assertEquals("http://10.0.2.2:8010/settings/user-agreement?lang=${java.util.Locale.getDefault().language}", transport.lastRequest.url)
        }

    @Test
    fun remoteSettings_refreshesMessageRuntimeFromGeneralEndpoint() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"app_name":"RedCode IM","message_runtime":{"server_storage_mode":"persist","content_audit_mode":"e2ee","updated_at":null,"updated_by":null}}""",
                    ),
                )
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val settings = repository.refreshGeneralSettings()

            assertTrue(settings.messageRuntime.isE2ee)
            assertEquals("persist", settings.messageRuntime.serverStorageMode)
            assertEquals("http://10.0.2.2:8010/settings/general", transport.lastRequest.url)
            assertEquals(settings, repository.settings.value)
        }

    @Test
    fun remoteSettings_parsesFriendRequestWithdrawSwitch() =
        runTest {
            for ((body, expected) in
                listOf(
                    """{"app_name":"RedCode IM","friend_request_withdraw_enabled":true}""" to true,
                    """{"app_name":"RedCode IM","friend_request_withdraw_enabled":false}""" to false,
                    // 旧服务端不返回该字段：保持允许撤回
                    """{"app_name":"RedCode IM"}""" to true,
                )
            ) {
                val transport = RecordingTransport(HttpResponse(200, body))
                val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))

                val settings = repository.refreshGeneralSettings()

                assertEquals(body, expected, settings.friendRequestWithdrawEnabled)
                assertEquals(body, expected, repository.settings.value.friendRequestWithdrawEnabled)
            }
        }

    @Test
    fun remoteSettings_ifStaleSkipsNetworkWhenFreshAndFetchesWhenStale() =
        runTest {
            var now = 1_000L
            val transport = CountingTransport { generalBody(true) }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), clock = { now })

            assertEquals(null, repository.lastRefreshedAt)
            repository.refreshGeneralSettingsIfStale()
            assertEquals(1, transport.requests)
            assertEquals(1_000L, repository.lastRefreshedAt)

            now += 59_999
            repository.refreshGeneralSettingsIfStale()
            assertEquals(1, transport.requests)

            now += 1
            repository.refreshGeneralSettingsIfStale()
            assertEquals(2, transport.requests)

            // maxAge = 0 总是视为过期；强制刷新永远发请求。
            now += 1
            repository.refreshGeneralSettingsIfStale(maxAgeMillis = 0)
            repository.refreshGeneralSettings()
            assertEquals(4, transport.requests)
        }

    @Test
    fun remoteSettings_concurrentIfStaleCallsShareOneRequest() =
        runTest {
            val gate = CompletableDeferred<Unit>()
            val transport = CountingTransport {
                gate.await()
                generalBody(false)
            }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), clock = { 0L })

            val calls = List(5) { index ->
                async { repository.refreshGeneralSettingsIfStale(maxAgeMillis = if (index == 0) 60_000 else 0) }
            }
            testScheduler.advanceUntilIdle()
            assertEquals(1, transport.requests)

            gate.complete(Unit)
            val results = calls.awaitAll()

            assertEquals(1, transport.requests)
            assertTrue(results.all { !it.friendRequestWithdrawEnabled })
        }

    @Test
    fun remoteSettings_ifStaleFailureKeepsLastKnownValueAndDoesNotThrow() =
        runTest {
            var now = 0L
            var response: () -> HttpResponse = { generalBody(false) }
            val transport = CountingTransport { response() }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), clock = { now })

            repository.refreshGeneralSettingsIfStale()
            assertEquals(false, repository.settings.value.friendRequestWithdrawEnabled)

            response = { HttpResponse(503, """{"message":"down"}""") }
            now += 60_000
            val result = repository.refreshGeneralSettingsIfStale()

            assertEquals(2, transport.requests)
            assertEquals(false, result.friendRequestWithdrawEnabled)
            assertEquals(false, repository.settings.value.friendRequestWithdrawEnabled)
            // 失败不更新刷新时间，下次按需刷新会重试。
            assertEquals(0L, repository.lastRefreshedAt)
            // 强制刷新仍把失败抛给调用方。
            assertTrue(runCatching { repository.refreshGeneralSettings() }.isFailure)
        }

    @Test
    fun remoteSettings_ifStaleFailureKeepsPersistedDisabledValue() =
        runTest {
            val cache = InMemoryGeneralSettingsCacheStore(false)
            val transport = CountingTransport { HttpResponse(503, """{"message":"offline"}""") }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), cache)

            val result = repository.refreshGeneralSettingsIfStale()

            assertEquals(1, transport.requests)
            assertEquals(false, result.friendRequestWithdrawEnabled)
            assertEquals(false, cache.loadFriendRequestWithdrawEnabled())
        }

    @Test
    fun remoteSettings_ifStalePropagatesCancellation() =
        runTest {
            val transport = CountingTransport { throw CancellationException("cancelled") }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))

            assertTrue(runCatching { repository.refreshGeneralSettingsIfStale() }.exceptionOrNull() is CancellationException)
        }

    @Test
    fun remoteSettings_loadsPersistedWithdrawSwitchAtStartupAndPersistsUpdates() =
        runTest {
            val cache = InMemoryGeneralSettingsCacheStore(false)
            val transport = CountingTransport { generalBody(true) }
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport), cache)

            // 网络返回前即为持久化的最后已知值。
            assertEquals(false, repository.settings.value.friendRequestWithdrawEnabled)
            assertEquals(0, transport.requests)

            repository.refreshGeneralSettings()
            assertEquals(true, repository.settings.value.friendRequestWithdrawEnabled)
            assertEquals(true, cache.loadFriendRequestWithdrawEnabled())

            // 未持久化过时默认允许撤回。
            val fresh = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))
            assertEquals(true, fresh.settings.value.friendRequestWithdrawEnabled)
        }

    @Test
    fun remoteSettings_markWithdrawDisabledUpdatesSharedCacheAndPersists() =
        runTest {
            val cache = InMemoryGeneralSettingsCacheStore()
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), CountingTransport { generalBody(true) }), cache)
            repository.refreshGeneralSettings()
            assertEquals(true, repository.settings.value.friendRequestWithdrawEnabled)

            repository.markFriendRequestWithdrawDisabled()

            assertEquals(false, repository.settings.value.friendRequestWithdrawEnabled)
            assertEquals(false, cache.loadFriendRequestWithdrawEnabled())
            // 重建仓库（模拟冷启动）沿用关闭状态。
            val restarted = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), CountingTransport { generalBody(true) }), cache)
            assertEquals(false, restarted.settings.value.friendRequestWithdrawEnabled)
        }

    private class CountingTransport(
        private val respond: suspend () -> HttpResponse,
    ) : HttpTransport {
        var requests = 0
            private set

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += 1
            return respond()
        }
    }

    private fun generalBody(withdrawEnabled: Boolean) =
        HttpResponse(200, """{"app_name":"RedCode IM","friend_request_withdraw_enabled":$withdrawEnabled}""")

    @Test
    fun remoteSettings_supportsPrivacyDocumentAndNotificationState() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"title":"隐私协议","content":"<p>privacy</p>","updated_at":"2026-07-05T00:00:00Z"}"""),
                )
            val repository = RemoteSettingsRepository(APIClient(RedCodeEnvironment.localEmulator(), transport))

            repository.setNotificationEnabled(false)
            val document = repository.fetchDocument(SettingsDocumentKind.PrivacyPolicy)

            assertEquals(false, repository.settings.value.notificationEnabled)
            assertEquals("隐私协议", document.title)
            assertEquals("2026-07-05T00:00:00Z", document.updatedAt)
            assertEquals("http://10.0.2.2:8010/settings/privacy-policy?lang=${java.util.Locale.getDefault().language}", transport.lastRequest.url)
        }
}
