package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.core.model.DocumentContent
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.NotificationPreferences
import com.redcode.im.androidapp.core.model.PrivacyPreferences
import com.redcode.im.androidapp.data.contacts.ContactsRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.settings.InMemoryGeneralSettingsCacheStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.settings.RemoteSettingsRepository
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.launch
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class ContactsAndSettingsViewModelTest {
    @Test
    fun contacts_slowProfileFetchDoesNotOverwriteSavedOrClearedRemark() = runTest {
        for (newRemark in listOf("New remark", "")) {
            val initial = Contact("race-user", "alice", "Alice", remark = "Old remark")
            val started = CompletableDeferred<Unit>()
            val release = CompletableDeferred<Unit>()
            val repository = object : ContactsRepository by InMemoryContactsRepository() {
                override suspend fun fetchUser(userId: String): Contact {
                    started.complete(Unit)
                    release.await()
                    return initial.copy(displayName = "Updated nickname", remark = null)
                }
                override suspend fun updateFriendRemark(friendUserId: String, remark: String?) = Unit
            }
            val viewModel = ContactsViewModel(repository)
            var displayed = initial
            viewModel.fetchUser(initial) { displayed = it }
            started.await()
            viewModel.updateRemark(initial, newRemark) { displayed = it }
            advanceUntilIdle()
            val expected = newRemark.takeIf { it.isNotEmpty() }
            assertEquals(expected, displayed.remark)
            release.complete(Unit)
            advanceUntilIdle()
            assertEquals(expected, displayed.remark)
            assertEquals("Updated nickname", displayed.displayName)
            viewModel.fetchUser(initial.copy(remark = "Updated elsewhere")) { displayed = it }
            advanceUntilIdle()
            assertEquals("Updated elsewhere", displayed.remark)
        }
    }

    @Test
    fun contacts_deleteInvalidatesOldFetchAndReaddedContactDoesNotInheritSavedRemark() = runTest {
        val initial = Contact("race-user", "alice", "Alice", remark = "Old remark")
        val started = CompletableDeferred<Unit>()
        val release = CompletableDeferred<Unit>()
        var delayFetch = true
        val repository = object : ContactsRepository by InMemoryContactsRepository() {
            override suspend fun fetchUser(userId: String): Contact {
                if (delayFetch) { started.complete(Unit); release.await() }
                return initial.copy(remark = null)
            }
            override suspend fun updateFriendRemark(friendUserId: String, remark: String?) = Unit
            override suspend fun deleteFriend(friendUserId: String) = Unit
        }
        val viewModel = ContactsViewModel(repository)
        viewModel.updateRemark(initial, "Saved remark") {}
        advanceUntilIdle()
        var oldCallbacks = 0
        viewModel.fetchUser(initial) { oldCallbacks++ }
        started.await()
        viewModel.deleteFriend(initial) {}
        advanceUntilIdle()
        delayFetch = false
        var readded: Contact? = null
        viewModel.fetchUser(initial.copy(remark = null)) { readded = it }
        advanceUntilIdle()
        assertEquals(initial.userId, readded?.userId)
        assertEquals(null, readded?.remark)
        viewModel.updateRemark(initial, "Readded remark") {}
        advanceUntilIdle()
        release.complete(Unit)
        advanceUntilIdle()
        assertEquals(0, oldCallbacks)
        viewModel.fetchUser(initial.copy(remark = "External new remark")) { readded = it }
        advanceUntilIdle()
        assertEquals("External new remark", readded?.remark)
    }

    @Test
    fun contacts_failedRemarkSaveDoesNotOverrideLaterProfile() = runTest {
        val initial = Contact("race-user", "alice", "Alice", remark = "Old remark")
        val repository = object : ContactsRepository by InMemoryContactsRepository() {
            override suspend fun fetchUser(userId: String) = initial.copy(displayName = "Updated nickname")
            override suspend fun updateFriendRemark(friendUserId: String, remark: String?) {
                error("save failed")
            }
        }
        val viewModel = ContactsViewModel(repository)
        var displayed = initial
        viewModel.updateRemark(initial, "New remark") { displayed = it }
        advanceUntilIdle()
        viewModel.fetchUser(initial) { displayed = it }
        advanceUntilIdle()
        assertEquals("Old remark", displayed.remark)
        assertEquals("Updated nickname", displayed.displayName)
    }
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun contacts_searchAndAddRetainsResultsAndSendsRequestMessage() =
        runTest {
            val viewModel = ContactsViewModel(InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.onQueryChange("alice")
            viewModel.search()
            advanceUntilIdle()
            val alice = viewModel.uiState.value.searchResults.single()
            viewModel.onFriendRequestMessageChange("a".repeat(81))
            assertEquals(80, viewModel.uiState.value.friendRequestMessage.length)
            viewModel.onFriendRequestMessageChange("Hi Alice")
            viewModel.addContact(alice)
            advanceUntilIdle()

            assertEquals("alice", viewModel.uiState.value.query)
            assertEquals(listOf(alice), viewModel.uiState.value.searchResults)
            assertEquals("", viewModel.uiState.value.friendRequestMessage)
            assertEquals(alice.userId, viewModel.uiState.value.outgoingRequests.single().counterpartyUserId)
            assertEquals("Hi Alice", viewModel.uiState.value.outgoingRequests.single().message)
            collectJob.cancel()
        }

    @Test
    fun contacts_refreshLoadsGroupDirectoryCountWhenProviderPresent() =
        runTest {
            var providerCalls = 0
            val viewModel =
                ContactsViewModel(
                    InMemoryContactsRepository(),
                    groupDirectoryCountProvider = {
                        providerCalls += 1
                        5
                    },
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals(5, viewModel.uiState.value.groupDirectoryCount)
            assertEquals(1, providerCalls)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchDefaultsToEnabledWithoutProvider() =
        runTest {
            val viewModel = ContactsViewModel(InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchOffHidesWithdrawAndBlocksCall() =
        runTest {
            var withdrawCalls = 0
            val repository = object : ContactsRepository by InMemoryContactsRepository() {
                override suspend fun withdrawFriendRequest(requestId: String) {
                    withdrawCalls += 1
                }
            }
            val settings = withdrawSettings { generalBody(false) }
            val viewModel = ContactsViewModel(repository, settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)
            viewModel.withdrawRequest("req-1")
            advanceUntilIdle()
            assertEquals(0, withdrawCalls)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchKeepsLastKnownValueWhenFetchFails() =
        runTest {
            var response: () -> HttpResponse = { generalBody(false) }
            val settings = withdrawSettings { response() }
            val viewModel = ContactsViewModel(InMemoryContactsRepository(), settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)

            response = { HttpResponse(503, """{"message":"network down"}""") }
            viewModel.refreshRequests()
            advanceUntilIdle()
            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)

            response = { generalBody(true) }
            viewModel.refreshRequests()
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchFetchFailureOnFirstLoadFallsBackToEnabled() =
        runTest {
            val settings = withdrawSettings { HttpResponse(503, """{"message":"offline"}""") }
            val viewModel = ContactsViewModel(InMemoryContactsRepository(), settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            assertEquals(1, settings.requests)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchUsesPersistedValueBeforeNetworkReturns() =
        runTest {
            val gate = CompletableDeferred<HttpResponse>()
            val settings = withdrawSettings(InMemoryGeneralSettingsCacheStore(false)) { gate.await() }
            val viewModel = ContactsViewModel(InMemoryContactsRepository(), settingsRepository = settings.repository)

            // 冷启动：网络未返回前，界面初始值即为持久化的“不允许撤回”。
            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)

            gate.complete(generalBody(true))
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawSwitchFollowsSharedRepositoryFlag() =
        runTest {
            var response: () -> HttpResponse = { generalBody(true) }
            var now = 0L
            val settings = withdrawSettings(clock = { now }) { response() }
            val viewModel = ContactsViewModel(InMemoryContactsRepository(), settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            assertEquals(1, settings.requests)

            // 其他入口（前台/WS 重连）刷新共享缓存后，ViewModel 直接反映。
            response = { generalBody(false) }
            now += 60_000
            settings.repository.refreshGeneralSettingsIfStale()
            advanceUntilIdle()
            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)

            // 进入“新的朋友”页时缓存仍新鲜：不重复请求。
            viewModel.onRequestsPageShown()
            advanceUntilIdle()
            assertEquals(2, settings.requests)

            response = { generalBody(true) }
            settings.repository.refreshGeneralSettings()
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)
            collectJob.cancel()
        }

    @Test
    fun contacts_withdrawDisabledServerErrorHidesWithdraw() =
        runTest {
            val repository = object : ContactsRepository by InMemoryContactsRepository() {
                override suspend fun withdrawFriendRequest(requestId: String) {
                    throw IllegalStateException("当前不允许撤回好友申请")
                }
            }
            val cache = InMemoryGeneralSettingsCacheStore()
            val settings = withdrawSettings(cache) { generalBody(true) }
            val viewModel = ContactsViewModel(repository, settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()
            assertEquals(true, viewModel.uiState.value.canWithdrawRequests)

            viewModel.withdrawRequest("req-1")
            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)
            // 403 快速路径写回共享缓存并持久化。
            assertEquals(false, settings.repository.settings.value.friendRequestWithdrawEnabled)
            assertEquals(false, cache.loadFriendRequestWithdrawEnabled())
            assertEquals("当前不允许撤回好友申请", viewModel.uiState.value.requestsError)
            assertEquals(emptySet<String>(), viewModel.uiState.value.submittingRequestIds)
            collectJob.cancel()
        }

    @Test
    fun contacts_spanishWithdrawDisabledServerErrorHidesWithdraw() =
        runTest {
            val repository = object : ContactsRepository by InMemoryContactsRepository() {
                override suspend fun withdrawFriendRequest(requestId: String) {
                    throw IllegalStateException("Actualmente no se permite retirar solicitudes de amistad")
                }
            }
            val settings = withdrawSettings { generalBody(true) }
            val viewModel = ContactsViewModel(repository, settingsRepository = settings.repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.withdrawRequest("req-1")
            advanceUntilIdle()

            assertEquals(false, viewModel.uiState.value.canWithdrawRequests)
            assertEquals(false, settings.repository.settings.value.friendRequestWithdrawEnabled)
            assertEquals(emptySet<String>(), viewModel.uiState.value.submittingRequestIds)
            collectJob.cancel()
        }

    private class WithdrawSettings(
        cache: InMemoryGeneralSettingsCacheStore,
        clock: () -> Long,
        respond: suspend () -> HttpResponse,
    ) {
        var requests = 0
            private set
        val repository =
            RemoteSettingsRepository(
                APIClient(
                    RedCodeEnvironment.localEmulator(),
                    object : HttpTransport {
                        override suspend fun execute(request: HttpRequest): HttpResponse {
                            requests += 1
                            return respond()
                        }
                    },
                ),
                cache,
                clock,
            )
    }

    private fun withdrawSettings(
        cache: InMemoryGeneralSettingsCacheStore = InMemoryGeneralSettingsCacheStore(),
        clock: () -> Long = { 0L },
        respond: suspend () -> HttpResponse,
    ) = WithdrawSettings(cache, clock, respond)

    private fun generalBody(withdrawEnabled: Boolean) =
        HttpResponse(200, """{"app_name":"RedCode IM","friend_request_withdraw_enabled":$withdrawEnabled}""")

    @Test
    fun contacts_groupDirectoryCountIsNullWithoutProvider() =
        runTest {
            val viewModel = ContactsViewModel(InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals(null, viewModel.uiState.value.groupDirectoryCount)
            collectJob.cancel()
        }

    @Test
    fun contacts_acceptIncomingRequestAddsContact() =
        runTest {
            val viewModel = ContactsViewModel(InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.respondRequest("request-mia", accept = true)
            advanceUntilIdle()

            assertEquals(FriendRequestStatus.Accepted, viewModel.uiState.value.incomingRequests.single().status)
            assertEquals("Mia", viewModel.uiState.value.contacts.single { it.userId == "user-mia" }.displayName)
            collectJob.cancel()
        }

    @Test
    fun contacts_openPrivateChatEmitsRoomId() =
        runTest {
            val viewModel = ContactsViewModel(InMemoryContactsRepository())
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            var openedRoomId = ""
            advanceUntilIdle()

            viewModel.openPrivateChat(Contact("user-bob", "bob", "Bob")) { roomId ->
                openedRoomId = roomId
            }
            advanceUntilIdle()

            assertEquals("room-private-user-bob", openedRoomId)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun contacts_updateRemarkAndDeleteFriendUpdateState() =
        runTest {
            val repository = InMemoryContactsRepository()
            val viewModel = ContactsViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            var updated: Contact? = null
            var deleted = false
            advanceUntilIdle()
            val alice = viewModel.uiState.value.contacts.first { it.userId == "user-alice" }

            viewModel.updateRemark(alice, " 小艾 ") { updated = it }
            advanceUntilIdle()

            assertEquals("小艾", updated?.remark)
            assertEquals("小艾", viewModel.uiState.value.contacts.first { it.userId == "user-alice" }.remark)

            viewModel.deleteFriend(alice) { deleted = true }
            advanceUntilIdle()

            assertEquals(true, deleted)
            assertEquals(emptyList<Contact>(), viewModel.uiState.value.contacts.filter { it.userId == "user-alice" })
            assertEquals(null, viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun contacts_fetchUserRefreshesSelectedContact() =
        runTest {
            val repository = InMemoryContactsRepository()
            val viewModel = ContactsViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            var loaded: Contact? = null
            advanceUntilIdle()
            val alice = viewModel.uiState.value.contacts.first { it.userId == "user-alice" }

            viewModel.fetchUser(alice) { loaded = it }
            advanceUntilIdle()

            assertEquals("user-alice", loaded?.userId)
            assertEquals("Alice", loaded?.displayName)
            collectJob.cancel()
        }

    @Test
    fun contacts_refreshFailureShowsError() =
        runTest {
            val viewModel =
                ContactsViewModel(
                    object : ContactsRepository {
                        override val contacts: Flow<List<Contact>> = MutableStateFlow(emptyList())
                        override val incomingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())
                        override val outgoingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())

                        override suspend fun refreshContacts() {
                            throw IllegalStateException("boom")
                        }

                        override suspend fun search(query: String): List<Contact> = emptyList()

                        override suspend fun addLocalContact(contact: Contact) = Unit
                    },
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            assertEquals("boom", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun contacts_operationFailuresSetErrorsAndBlankRoomDoesNotOpen() =
        runTest {
            val contactState = MutableStateFlow(listOf(Contact("user-a", "alice", "Alice")))
            val repository =
                object : ContactsRepository {
                    override val contacts: Flow<List<Contact>> = contactState
                    override val incomingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())
                    override val outgoingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())

                    override suspend fun search(query: String): List<Contact> {
                        throw IllegalStateException("search failed")
                    }

                    override suspend fun addLocalContact(contact: Contact) = Unit

                    override suspend fun sendFriendRequest(targetUserId: String, message: String?) {
                        throw IllegalStateException("request failed")
                    }

                    override suspend fun ensurePrivateChat(friendUserId: String): String? = ""
                }
            val viewModel = ContactsViewModel(repository)
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            var opened = false
            advanceUntilIdle()

            viewModel.onQueryChange("alice")
            viewModel.search()
            advanceUntilIdle()
            assertEquals("search failed", viewModel.uiState.value.errorMessage)

            viewModel.addContact(Contact("user-a", "alice", "Alice"))
            advanceUntilIdle()
            assertEquals("request failed", viewModel.uiState.value.errorMessage)

            viewModel.openPrivateChat(Contact("user-a", "alice", "Alice")) {
                opened = true
            }
            advanceUntilIdle()

            assertEquals(false, opened)
            assertEquals(false, viewModel.uiState.value.isSubmitting)
            collectJob.cancel()
        }

    @Test
    fun contacts_respondFailureAndOpenFailureSetErrors() =
        runTest {
            val viewModel =
                ContactsViewModel(
                    object : ContactsRepository {
                        override val contacts: Flow<List<Contact>> = MutableStateFlow(emptyList())
                        override val incomingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())
                        override val outgoingRequests: Flow<List<FriendRequest>> = MutableStateFlow(emptyList())

                        override suspend fun search(query: String): List<Contact> = emptyList()

                        override suspend fun addLocalContact(contact: Contact) = Unit

                        override suspend fun respondFriendRequest(requestId: String, accept: Boolean) {
                            throw IllegalStateException("respond failed")
                        }

                        override suspend fun ensurePrivateChat(friendUserId: String): String? {
                            throw IllegalStateException("open failed")
                        }
                    },
                )
            val collectJob = backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect() }
            advanceUntilIdle()

            viewModel.respondRequest("missing", accept = false)
            advanceUntilIdle()
            assertEquals("respond failed", viewModel.uiState.value.requestsError)

            viewModel.openPrivateChat(Contact("user-a", "alice", "Alice")) {}
            advanceUntilIdle()
            assertEquals("open failed", viewModel.uiState.value.errorMessage)
            collectJob.cancel()
        }

    @Test
    fun settings_toggleNotification() =
        runTest {
            val viewModel = SettingsViewModel(InMemorySettingsRepository())

            viewModel.toggleNotification()
            advanceUntilIdle()

            assertEquals(false, viewModel.settings.value.notificationEnabled)
            viewModel.toggleNotification()
            advanceUntilIdle()
            assertEquals(true, viewModel.settings.value.notificationEnabled)
        }

    @Test
    fun notificationPermissionGrantSetsEnabledWithoutReversingAnAlreadyEnabledPreference() = runTest {
        val viewModel = SettingsViewModel(InMemorySettingsRepository())
        viewModel.setNotificationEnabled(true)
        advanceUntilIdle()
        assertEquals(true, viewModel.settings.value.notificationEnabled)
        viewModel.setNotificationEnabled(false)
        advanceUntilIdle()
        viewModel.setNotificationEnabled(true)
        viewModel.setNotificationEnabled(true)
        advanceUntilIdle()
        assertEquals(true, viewModel.settings.value.notificationEnabled)
    }

    @Test
    fun settings_loadAndDismissDocument() =
        runTest {
            val viewModel =
                SettingsViewModel(
                    InMemorySettingsRepository(
                        mapOf(
                            SettingsDocumentKind.PrivacyPolicy to DocumentContent("隐私协议", "privacy"),
                            SettingsDocumentKind.UserAgreement to DocumentContent("用户协议", "terms"),
                        ),
                    ),
                )

            viewModel.loadDocument(SettingsDocumentKind.PrivacyPolicy)
            advanceUntilIdle()

            assertEquals("隐私协议", viewModel.document.value.document?.title)
            assertEquals(false, viewModel.document.value.isLoading)

            viewModel.dismissDocument()
            assertEquals(null, viewModel.document.value.kind)
        }

    @Test
    fun settings_loadDocumentFailureShowsFallbackMessage() =
        runTest {
            val viewModel =
                SettingsViewModel(
                    object : SettingsRepository {
                        override val settings = MutableStateFlow(AppSettings())

                        override suspend fun setNotificationEnabled(enabled: Boolean) {
                            settings.value = settings.value.copy(notificationEnabled = enabled)
                        }

                        override suspend fun fetchDocument(kind: SettingsDocumentKind): DocumentContent {
                            throw RuntimeException()
                        }
                    },
                )

            viewModel.loadDocument(SettingsDocumentKind.UserAgreement)
            advanceUntilIdle()

            assertEquals("用户协议加载失败", viewModel.document.value.errorMessage)
            assertEquals(null, viewModel.document.value.document)
        }

    @Test
    fun settings_updateNotificationPreferences() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), store)

            viewModel.updateNotifications { it.copy(mentions = false, summaries = false, fileAlerts = true) }
            advanceUntilIdle()

            assertEquals(
                NotificationPreferences(mentions = false, summaries = false, fileAlerts = true),
                store.notifications.first(),
            )
        }

    @Test
    fun settings_updatePrivacyPreferences() =
        runTest {
            val store = InMemoryUserPreferenceStore()
            val viewModel = SettingsViewModel(InMemorySettingsRepository(), store)

            viewModel.updatePrivacy { it.copy(readReceipt = false, typingStatus = false, autoDownloadMedia = true) }
            advanceUntilIdle()

            assertEquals(
                PrivacyPreferences(readReceipt = false, typingStatus = false, autoDownloadMedia = true),
                store.privacy.first(),
            )
        }
}
