package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.chat.ChatFolderDraft
import com.redcode.im.androidapp.data.chat.ChatFolderManagementRepository
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.usersettings.UserSettings
import com.redcode.im.androidapp.data.usersettings.UserSettingsPatch
import com.redcode.im.androidapp.data.usersettings.UserSettingsRepository
import com.redcode.im.androidapp.data.usersettings.UserSettingsResetResult
import com.redcode.im.androidapp.data.usersettings.UserSettingsUpdateEvent
import com.redcode.im.androidapp.data.usersettings.V4FriendRequestPolicy
import com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4FontScale
import java.io.IOException
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

@OptIn(ExperimentalCoroutinesApi::class)
class V4SettingsModelsTest {
    @After
    fun tearDown() = AppEdition.debugOverride(null)

    private val t1 = Instant.parse("2026-11-20T10:00:00Z")
    private val t2 = Instant.parse("2026-11-20T10:00:05Z")

    // region 用户设置控制器

    private class FakeSettingsRepo(var current: UserSettings = UserSettings(updatedAt = Instant.parse("2026-11-20T10:00:00Z"))) : UserSettingsRepository {
        var fetchFailure: Throwable? = null
        var updateFailure: Throwable? = null
        var resetFailure: Throwable? = null
        var gate: CompletableDeferred<Unit>? = null
        val patches = mutableListOf<UserSettingsPatch>()
        var fetches = 0

        override suspend fun fetch(): UserSettings {
            fetches++
            fetchFailure?.let { throw it }
            return current
        }

        override suspend fun update(patch: UserSettingsPatch): UserSettings {
            patches += patch
            gate?.await()
            updateFailure?.let { throw it }
            current = current.applying(patch).copy(updatedAt = (current.updatedAt ?: Instant.EPOCH).plusSeconds(1))
            return current
        }

        override suspend fun resetNotifications(): UserSettingsResetResult {
            resetFailure?.let { throw it }
            current = current.copy(notifyPrivate = true, notifyGroup = true, notifyShowPreview = true, updatedAt = Instant.parse("2026-11-20T11:00:00Z"))
            return UserSettingsResetResult(current, 3)
        }
    }

    @Test
    fun load_marksSupportedAndShowsServerSettings() =
        runTest {
            val repo = FakeSettingsRepo(UserSettings(lastSeenVisibility = V4PrivacyAudience.Nobody, updatedAt = t1))
            val controller = V4UserSettingsController(repo)
            assertEquals(V4ServerSettingsSupport.Unknown, controller.state.value.support)
            assertFalse(controller.state.value.showsServerSettings)
            controller.load()
            assertEquals(V4ServerSettingsSupport.Supported, controller.state.value.support)
            assertTrue(controller.state.value.showsServerSettings)
            assertEquals(V4PrivacyAudience.Nobody, controller.state.value.settings?.lastSeenVisibility)
            assertFalse(controller.state.value.isLoading)
        }

    @Test
    fun load_onV3ServerHidesServerItemsAndUpdatesSendNothing() =
        runTest {
            listOf(
                NetworkFailure(statusCode = 404, message = "x"),
                NetworkFailure(statusCode = 405, message = "x"),
                NetworkFailure(statusCode = 403, message = "x"),
                NetworkFailure(statusCode = 400, message = "x"),
            ).forEach { failure ->
                val repo = FakeSettingsRepo().apply { fetchFailure = failure }
                val controller = V4UserSettingsController(repo)
                controller.load()
                assertEquals("status ${failure.statusCode}", V4ServerSettingsSupport.Unsupported, controller.state.value.support)
                assertFalse(controller.update(UserSettingsPatch(notifyGroup = false)))
                assertTrue(repo.patches.isEmpty())
            }
            // 带业务码的 404 / 403 是真实业务错误，不当作旧服务端。
            val repo = FakeSettingsRepo().apply { fetchFailure = NetworkFailure(statusCode = 403, message = "x", code = 40301) }
            val controller = V4UserSettingsController(repo)
            controller.load()
            assertEquals(V4ServerSettingsSupport.Unknown, controller.state.value.support)
            assertFalse(V4UserSettingsController(null).state.value.showsServerSettings)
            assertEquals(V4ServerSettingsSupport.Unsupported, V4UserSettingsController(null).state.value.support)
        }

    @Test
    fun load_networkErrorKeepsKnownValues() =
        runTest {
            val repo = FakeSettingsRepo(UserSettings(notifyGroup = false, updatedAt = t1))
            val controller = V4UserSettingsController(repo)
            controller.load()
            repo.fetchFailure = IOException("offline")
            controller.load()
            assertEquals(false, controller.state.value.settings?.notifyGroup)
            assertEquals(V4ServerSettingsSupport.Supported, controller.state.value.support)
        }

    @Test
    fun update_isOptimisticThenAcceptsServerResult() =
        runTest(UnconfinedTestDispatcher()) {
            val repo = FakeSettingsRepo()
            val controller = V4UserSettingsController(repo)
            controller.load()
            repo.gate = CompletableDeferred()
            val job = launch { controller.update(UserSettingsPatch(phoneVisibility = V4PrivacyAudience.Nobody)) }
            // 请求挂起时界面已是新值。
            assertEquals(V4PrivacyAudience.Nobody, controller.state.value.settings?.phoneVisibility)
            repo.gate?.complete(Unit)
            job.join()
            assertEquals(V4PrivacyAudience.Nobody, controller.state.value.settings?.phoneVisibility)
            assertEquals(t1.plusSeconds(1), controller.state.value.settings?.updatedAt)
            assertEquals(listOf(UserSettingsPatch(phoneVisibility = V4PrivacyAudience.Nobody)), repo.patches)
            assertNull(controller.state.value.notice)
            assertFalse(controller.update(UserSettingsPatch()))
        }

    @Test
    fun update_failureRollsBackOnlyTouchedFieldsAndKeepsNewerRemoteValues() =
        runTest(UnconfinedTestDispatcher()) {
            val repo = FakeSettingsRepo()
            val controller = V4UserSettingsController(repo)
            controller.load()
            repo.gate = CompletableDeferred()
            repo.updateFailure = IOException("offline")
            val job = launch { controller.update(UserSettingsPatch(notifyPrivate = false, readReceiptsEnabled = false)) }
            // 请求期间其它设备改了已读回执（更新的时间）与私聊通知以外的项。
            controller.apply(UserSettingsUpdateEvent(UserSettings(notifyPrivate = false, readReceiptsEnabled = true, notifyGroup = false, updatedAt = t2), false))
            repo.gate?.complete(Unit)
            job.join()
            val settings = controller.state.value.settings!!
            // 私聊通知仍等于乐观值 → 回滚；已读回执被其它端改成 true（不等于乐观值）→ 不动；群聊通知不是本次字段 → 不动。
            assertEquals(true, settings.notifyPrivate)
            assertEquals(true, settings.readReceiptsEnabled)
            assertEquals(false, settings.notifyGroup)
            assertEquals(V4SettingsNotice.SaveFailed, controller.state.value.notice)
            assertEquals(AppText.string(R.string.v4_settings_save_failed), controller.state.value.notice!!.text())
            controller.clearNotice()
            assertNull(controller.state.value.notice)
        }

    @Test
    fun update_missingEndpointDuringSaveMarksUnsupported() =
        runTest {
            val repo = FakeSettingsRepo()
            val controller = V4UserSettingsController(repo)
            controller.load()
            repo.updateFailure = NetworkFailure(statusCode = 404, message = "x")
            assertFalse(controller.update(UserSettingsPatch(discoverableByPhone = false)))
            assertEquals(true, controller.state.value.settings?.discoverableByPhone)
            assertEquals(V4ServerSettingsSupport.Unsupported, controller.state.value.support)
        }

    @Test
    fun resetNotifications_appliesResultAndRefreshesChats() =
        runTest {
            val repo = FakeSettingsRepo(UserSettings(notifyPrivate = false, updatedAt = t1))
            var refreshed = 0
            val controller = V4UserSettingsController(repo, onRoomNotificationsReset = { refreshed++ })
            controller.load()
            assertTrue(controller.resetNotifications())
            assertEquals(true, controller.state.value.settings?.notifyPrivate)
            assertEquals(1, refreshed)
            assertEquals(V4SettingsNotice.ResetDone, controller.state.value.notice)
            assertEquals(AppText.string(R.string.v4_notifications_reset_done), V4SettingsNotice.ResetDone.text())
            repo.resetFailure = NetworkFailure(statusCode = 500, message = "boom")
            assertFalse(controller.resetNotifications())
            assertTrue(controller.state.value.notice is V4SettingsNotice.ResetFailed)
            assertFalse(controller.state.value.isResetting)
            assertFalse(V4UserSettingsController(null).resetNotifications())
        }

    @Test
    fun wsEvents_mergeByUpdatedAtNewestWins() =
        runTest {
            val controller = V4UserSettingsController(FakeSettingsRepo())
            controller.load()
            val payload = JsonObject(mapOf("notify_group" to JsonPrimitive(false), "updated_at" to JsonPrimitive("2026-11-20T10:00:05Z")))
            controller.applyEvent(payload)
            assertEquals(false, controller.state.value.settings?.notifyGroup)
            // 更旧的事件忽略。
            controller.apply(UserSettingsUpdateEvent(UserSettings(notifyGroup = true, updatedAt = t1), false))
            assertEquals(false, controller.state.value.settings?.notifyGroup)
            // 相同时间取后到的。
            controller.apply(UserSettingsUpdateEvent(UserSettings(notifyGroup = true, updatedAt = t2), false))
            assertEquals(true, controller.state.value.settings?.notifyGroup)
            // 没有时间的默认值不覆盖已保存的。
            controller.apply(UserSettingsUpdateEvent(UserSettings(notifyGroup = false, updatedAt = null), false))
            assertEquals(true, controller.state.value.settings?.notifyGroup)
            controller.clear()
            assertNull(controller.state.value.settings)
            assertEquals(V4ServerSettingsSupport.Unknown, controller.state.value.support)
        }

    @Test
    fun mergedAndRollback_pureRules() {
        val base = UserSettings(updatedAt = null)
        assertEquals(base, V4UserSettingsController.merged(null, base))
        val saved = UserSettings(notifyPrivate = false, updatedAt = t1)
        assertEquals(saved, V4UserSettingsController.merged(base, saved))
        val previous = UserSettings(lastSeenVisibility = V4PrivacyAudience.Contacts, friendRequestPolicy = V4FriendRequestPolicy.Everyone, linkPreviewEnabled = true)
        val patch = UserSettingsPatch(lastSeenVisibility = V4PrivacyAudience.Nobody, friendRequestPolicy = V4FriendRequestPolicy.Nobody, linkPreviewEnabled = false, notifyShowPreview = false, phoneVisibility = V4PrivacyAudience.Everyone)
        val optimistic = previous.applying(patch)
        val reverted = V4UserSettingsController.rollback(optimistic, optimistic, previous, patch)
        assertEquals(previous, reverted)
    }

    @Test
    fun privacyPickers_mapOptionsAndPatches() {
        val settings = UserSettings(phoneVisibility = V4PrivacyAudience.Nobody, lastSeenVisibility = V4PrivacyAudience.Contacts, friendRequestPolicy = V4FriendRequestPolicy.FriendsOfFriends)
        assertEquals(2, V4PrivacyPicker.Phone.selectedIndex(settings))
        assertEquals(1, V4PrivacyPicker.LastSeen.selectedIndex(settings))
        assertEquals(1, V4PrivacyPicker.FriendRequests.selectedIndex(settings))
        assertEquals(UserSettingsPatch(phoneVisibility = V4PrivacyAudience.Everyone), V4PrivacyPicker.Phone.patch(0))
        assertEquals(UserSettingsPatch(lastSeenVisibility = V4PrivacyAudience.Nobody), V4PrivacyPicker.LastSeen.patch(2))
        assertEquals(UserSettingsPatch(friendRequestPolicy = V4FriendRequestPolicy.FriendsOfFriends), V4PrivacyPicker.FriendRequests.patch(1))
        assertEquals(listOf(R.string.v4_privacy_everyone, R.string.v4_privacy_contacts, R.string.v4_privacy_nobody), V4PrivacyPicker.Phone.optionLabels)
        assertEquals(listOf(R.string.v4_privacy_everyone, R.string.v4_privacy_friends_of_friends, R.string.v4_privacy_nobody), V4PrivacyPicker.FriendRequests.optionLabels)
        V4PrivacyPicker.entries.forEach { assertTrue(AppText.string(it.titleRes).isNotBlank()) }
    }

    // endregion

    // region 首页入口

    @Test
    fun settingsEntries_languageOnlyInNormalEditionAndFoldersOnlyOnV4Server() {
        val normal = V4SettingsEntry.visibleSections(AppEdition.Normal, foldersSupported = true).flatten()
        val es = V4SettingsEntry.visibleSections(AppEdition.SpanishFixed, foldersSupported = true).flatten()
        assertTrue(V4SettingsEntry.Language in normal)
        assertFalse(V4SettingsEntry.Language in es)
        assertEquals(normal - V4SettingsEntry.Language, es)
        val v3 = V4SettingsEntry.visibleSections(AppEdition.Normal, foldersSupported = false).flatten()
        assertFalse(V4SettingsEntry.Folders in v3)
        assertFalse(V4SettingsEntry.Folders in V4SettingsEntry.visibleSections(AppEdition.Normal, foldersSupported = null).flatten())
        // 本机与现有入口照常。
        listOf(V4SettingsEntry.Notifications, V4SettingsEntry.Chat, V4SettingsEntry.Privacy, V4SettingsEntry.Appearance, V4SettingsEntry.AccountSecurity, V4SettingsEntry.About).forEach {
            assertTrue(it in v3)
        }
        assertEquals(4, V4SettingsEntry.visibleSections(AppEdition.SpanishFixed, foldersSupported = false).size)
        assertEquals("settings-account", V4SettingsEntry.AccountSecurity.testTag)
        assertEquals("settings-language", V4SettingsEntry.Language.testTag)
        V4SettingsEntry.entries.forEach { assertTrue(AppText.string(it.titleRes).isNotBlank()) }
    }

    // endregion

    // region 分组规则

    @Test
    fun folderRules_validateBoundariesLikeServer() {
        assertEquals(V4ChatFolderRules.Issue.NameEmpty, V4ChatFolderRules.validate(ChatFolderDraft(name = "   ")))
        assertNull(V4ChatFolderRules.validate(ChatFolderDraft(name = "a".repeat(24))))
        assertEquals(V4ChatFolderRules.Issue.NameTooLong, V4ChatFolderRules.validate(ChatFolderDraft(name = "a".repeat(25))))
        // 首尾空白不计。
        assertNull(V4ChatFolderRules.validate(ChatFolderDraft(name = "  " + "a".repeat(24) + "  ")))
        // 按码点计数：24 个表情（每个两个 UTF-16 单元）合法。
        assertNull(V4ChatFolderRules.validate(ChatFolderDraft(name = "😀".repeat(24))))
        assertEquals(V4ChatFolderRules.Issue.NameTooLong, V4ChatFolderRules.validate(ChatFolderDraft(name = "😀".repeat(25))))
        assertNull(V4ChatFolderRules.validate(ChatFolderDraft(name = "VIP", emoji = "a".repeat(16))))
        assertEquals(V4ChatFolderRules.Issue.EmojiTooLong, V4ChatFolderRules.validate(ChatFolderDraft(name = "VIP", emoji = "a".repeat(17))))
        assertNull(V4ChatFolderRules.validate(ChatFolderDraft(name = "VIP", includeRoomIds = (1..200).map { "r$it" })))
        assertEquals(V4ChatFolderRules.Issue.TooManyRooms, V4ChatFolderRules.validate(ChatFolderDraft(name = "VIP", excludeRoomIds = (1..201).map { "r$it" })))
        assertTrue(V4ChatFolderRules.canCreate(19, 20))
        assertFalse(V4ChatFolderRules.canCreate(20, 20))
        assertTrue(V4ChatFolderRules.hasNoInclusion(ChatFolderDraft(name = "x")))
        assertFalse(V4ChatFolderRules.hasNoInclusion(ChatFolderDraft(name = "x", includeTypes = ChatFolder.INCLUDE_GROUP)))
        listOf(
            V4ChatFolderRules.Issue.NameEmpty,
            V4ChatFolderRules.Issue.NameTooLong,
            V4ChatFolderRules.Issue.EmojiTooLong,
            V4ChatFolderRules.Issue.TooManyRooms,
            V4ChatFolderRules.Issue.LimitReached(20),
        ).forEach { assertTrue(V4ChatFolderRules.message(it).isNotBlank()) }
        assertTrue(V4ChatFolderRules.message(V4ChatFolderRules.Issue.LimitReached(20)).contains("20"))
    }

    @Test
    fun folderRules_bitsSummaryAndOrdering() {
        assertEquals(listOf(1, 2, 4, 8, 16), V4ChatFolderRules.includeOptions.map { it.bit })
        assertEquals(listOf(1, 2, 4), V4ChatFolderRules.excludeOptions.map { it.bit })
        assertEquals(3, V4ChatFolderRules.toggle(1, 2))
        assertEquals(1, V4ChatFolderRules.toggle(3, 2))
        assertEquals(listOf("a", "b"), V4ChatFolderRules.toggleRoom(listOf("a"), "b"))
        assertEquals(listOf("a"), V4ChatFolderRules.toggleRoom(listOf("a", "b"), "b"))
        assertEquals(AppText.string(R.string.v4_folder_summary_none), V4ChatFolderRules.summary(ChatFolderDraft(name = "x", excludeFlags = 0)))
        val summary =
            V4ChatFolderRules.summary(
                ChatFolderDraft(name = "x", includeTypes = ChatFolder.INCLUDE_PRIVATE or ChatFolder.INCLUDE_GROUP, includeRoomIds = listOf("r1"), excludeFlags = ChatFolder.EXCLUDE_MUTED, excludeRoomIds = listOf("r2", "r3")),
            )
        assertTrue(summary.contains(AppText.string(R.string.v4_folder_type_private)))
        assertTrue(summary.contains(AppText.string(R.string.v4_folder_type_groups)))
        assertTrue(summary.contains(AppText.string(R.string.v4_folder_exclude_muted)))
        assertEquals(3, summary.split(" · ").size)
        assertEquals(listOf("b", "c", "a"), V4ChatFolderRules.moving(listOf("a", "b", "c"), 0, 2))
        assertEquals(listOf("c", "a", "b"), V4ChatFolderRules.moving(listOf("a", "b", "c"), 2, 0))
        assertEquals(listOf("a", "b"), V4ChatFolderRules.moving(listOf("a", "b"), 0, 5))
        assertEquals(2, V4ChatFolderRules.dragTarget(1, 60f, 58f, 3))
        assertEquals(1, V4ChatFolderRules.dragTarget(1, 20f, 58f, 3))
        assertEquals(0, V4ChatFolderRules.dragTarget(1, -500f, 58f, 3))
        assertEquals(1, V4ChatFolderRules.dragTarget(1, 60f, 0f, 3))
        val folder = ChatFolder(id = "f", name = "VIP", emoji = "💼", includeTypes = 2, includeRoomIds = setOf("r"), excludeFlags = 4)
        val draft = ChatFolderDraft.from(folder)
        assertEquals("VIP", draft.name)
        assertEquals(listOf("r"), draft.includeRoomIds)
        // 新建默认排除已归档（原型 folderForm）。
        assertEquals(ChatFolder.EXCLUDE_ARCHIVED, ChatFolderDraft().excludeFlags)
    }

    // endregion

    // region 分组管理

    private class FolderChatRepository(initial: List<ChatFolder>) : ChatRepository {
        val folders = MutableStateFlow(initial)
        var refreshes = 0
        override val chats: Flow<List<ChatSummary>> = flowOf(emptyList())

        override fun messages(roomId: String): Flow<List<ChatMessage>> = flowOf(emptyList())

        override suspend fun sendText(roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?): ChatMessage = error("unused")

        override suspend fun markRead(roomId: String) = Unit

        override val chatFolders: Flow<List<ChatFolder>> = folders

        override suspend fun refreshChatFolders() {
            refreshes++
        }

        override suspend fun applyChatFolderChanges(changes: List<ChatFolder>) {
            folders.value = com.redcode.im.androidapp.core.model.mergeChatFolders(folders.value, changes, full = false)
        }

        override suspend fun replaceChatFolders(folders: List<ChatFolder>) {
            this.folders.value = folders
        }
    }

    private class FakeFolderApi : ChatFolderManagementRepository {
        var failure: Throwable? = null
        var reorderResult: List<ChatFolder>? = null
        val calls = mutableListOf<String>()
        val folderOrderSnapshots = mutableListOf<List<String>>()
        var observe: (() -> List<String>)? = null

        override suspend fun create(draft: ChatFolderDraft): ChatFolder {
            calls += "create:${draft.name}"
            failure?.let { throw it }
            return ChatFolder(id = "new", name = draft.name.trim(), position = 9, updatedAt = Instant.parse("2026-11-20T10:00:00Z"))
        }

        override suspend fun update(id: String, draft: ChatFolderDraft, clearEmoji: Boolean): ChatFolder {
            calls += "update:$id:$clearEmoji"
            failure?.let { throw it }
            return ChatFolder(id = id, name = draft.name, position = 0, updatedAt = Instant.parse("2026-11-20T10:00:09Z"))
        }

        override suspend fun delete(id: String): ChatFolder {
            calls += "delete:$id"
            failure?.let { throw it }
            return ChatFolder(id = id, name = "x", updatedAt = Instant.parse("2026-11-20T10:00:09Z"), deletedAt = Instant.parse("2026-11-20T10:00:09Z"))
        }

        override suspend fun reorder(ids: List<String>): List<ChatFolder> {
            calls += "reorder:${ids.joinToString(",")}"
            observe?.let { folderOrderSnapshots += it() }
            failure?.let { throw it }
            return reorderResult.orEmpty()
        }
    }

    private val a = ChatFolder(id = "a", name = "A", emoji = "💼", position = 0)
    private val b = ChatFolder(id = "b", name = "B", position = 1)

    @Test
    fun folderManager_createUpdateDeleteWriteBackToChatList() =
        runTest {
            val chats = FolderChatRepository(listOf(a, b))
            val api = FakeFolderApi()
            val manager = V4ChatFolderManager(api, chats)
            assertNull(manager.create(ChatFolderDraft(name = " Nuevo "), existing = 2, max = 20))
            assertEquals(listOf("a", "b", "new"), chats.folders.value.map { it.id })
            // 清除图标时发 emoji: null。
            assertNull(manager.update(a, ChatFolderDraft(name = "A2", emoji = ""), max = 20))
            assertEquals("A2", chats.folders.value.first { it.id == "a" }.name)
            assertNull(manager.delete(b, chats.folders.value, max = 20))
            assertFalse(chats.folders.value.any { it.id == "b" })
            assertEquals(listOf("create: Nuevo ", "update:a:true", "delete:b"), api.calls)
        }

    @Test
    fun folderManager_localValidationAndLimitSendNoRequest() =
        runTest {
            val api = FakeFolderApi()
            val manager = V4ChatFolderManager(api, FolderChatRepository(emptyList()))
            assertEquals(V4ChatFolderManager.Failure.Invalid(V4ChatFolderRules.Issue.LimitReached(20)), manager.create(ChatFolderDraft(name = "x"), existing = 20, max = 20))
            assertEquals(V4ChatFolderManager.Failure.Invalid(V4ChatFolderRules.Issue.NameEmpty), manager.create(ChatFolderDraft(name = ""), existing = 0, max = 20))
            assertEquals(V4ChatFolderManager.Failure.Invalid(V4ChatFolderRules.Issue.NameEmpty), manager.update(a, ChatFolderDraft(name = " "), max = 20))
            assertTrue(api.calls.isEmpty())
        }

    @Test
    fun folderManager_mapsServerErrors() =
        runTest {
            val chats = FolderChatRepository(listOf(a))
            val api = FakeFolderApi()
            val manager = V4ChatFolderManager(api, chats)
            api.failure = NetworkFailure(statusCode = 422, message = "x", code = 50001)
            assertEquals(V4ChatFolderManager.Failure.Invalid(V4ChatFolderRules.Issue.LimitReached(20)), manager.create(ChatFolderDraft(name = "x"), 3, 20))
            api.failure = NetworkFailure(statusCode = 404, message = "x", code = 40401)
            assertEquals(V4ChatFolderManager.Failure.NotFound, manager.update(a, ChatFolderDraft(name = "x"), 20))
            assertEquals(1, chats.refreshes)
            api.failure = NetworkFailure(statusCode = 404, message = "x")
            assertEquals(V4ChatFolderManager.Failure.Unsupported, manager.delete(a, listOf(a), 20))
            api.failure = IOException("offline")
            val other = manager.create(ChatFolderDraft(name = "x"), 0, 20)
            assertTrue(other is V4ChatFolderManager.Failure.Other)
            assertTrue(manager.message(other!!).isNotBlank())
            assertEquals(AppText.string(R.string.v4_folder_error_gone), manager.message(V4ChatFolderManager.Failure.NotFound))
            assertEquals(AppText.string(R.string.v4_settings_server_unsupported), manager.message(V4ChatFolderManager.Failure.Unsupported))
            assertTrue(manager.message(V4ChatFolderManager.Failure.Invalid(V4ChatFolderRules.Issue.NameEmpty)).isNotBlank())
            assertEquals(V4ChatFolderManager.Failure.Unsupported, V4ChatFolderManager(null, chats).create(ChatFolderDraft(name = "x"), 0, 20))
        }

    @Test
    fun folderManager_reorderIsOptimisticAndRollsBackOnFailure() =
        runTest {
            val chats = FolderChatRepository(listOf(a, b))
            val api = FakeFolderApi().apply { observe = { chats.folders.value.map { it.id } } }
            val manager = V4ChatFolderManager(api, chats)
            // 顺序没变不发请求。
            assertNull(manager.reorder(listOf(a, b), listOf("a", "b"), 20))
            assertTrue(api.calls.isEmpty())
            api.reorderResult = listOf(b.copy(position = 0), a.copy(position = 1))
            assertNull(manager.reorder(listOf(a, b), listOf("b", "a"), 20))
            // 请求返回前胶囊顺序已变。
            assertEquals(listOf("b", "a"), api.folderOrderSnapshots.last())
            assertEquals(listOf("b", "a"), chats.folders.value.map { it.id })
            api.failure = IOException("offline")
            val original = chats.folders.value
            assertTrue(manager.reorder(original, listOf("a", "b"), 20) is V4ChatFolderManager.Failure.Other)
            assertEquals(listOf("a", "b"), api.folderOrderSnapshots.last())
            assertEquals(original, chats.folders.value)
        }

    // endregion

    // region 外观、我的、杂项

    @Test
    fun wallpaperOptions_roundTripAndFallback() {
        V4ChatWallpaperOption.entries.forEach { assertEquals(it, V4ChatWallpaperOption.fromPersisted(it.persistedId)) }
        assertEquals(V4ChatWallpaperOption.Classic, V4ChatWallpaperOption.fromPersisted("v3-warm"))
        assertEquals(V4ChatWallpaperOption.Classic, V4ChatWallpaperOption.fromPersisted(null))
        assertEquals(listOf(null, 5, 4, 1, 2, null), V4ChatWallpaperOption.entries.map { it.avatarGradient })
        assertEquals(V4ChatWallpaperOption.entries.map { it.persistedId }.toSet(), V4Appearance.WALLPAPER_IDS)
        assertEquals("sky", V4Appearance.fromPersisted(null, null, null, wallpaperId = "sky").wallpaperId)
        assertEquals("classic", V4Appearance.fromPersisted(null, null, null, wallpaperId = "nope").wallpaperId)
    }

    @Test
    fun fontSlider_mapsFourSteps() {
        assertEquals(0, V4FontSlider.index(V4FontScale.Small))
        assertEquals(3, V4FontSlider.index(V4FontScale.ExtraLarge))
        assertEquals(V4FontScale.Standard, V4FontSlider.scale(1.4f))
        assertEquals(V4FontScale.Large, V4FontSlider.scale(1.6f))
        assertEquals(V4FontScale.ExtraLarge, V4FontSlider.scale(9f))
        assertEquals(V4FontScale.Small, V4FontSlider.scale(-1f))
    }

    @Test
    fun mineInfo_phoneAndHandle() {
        assertEquals("+5215512345678", V4MineInfo.phone("5215512345678"))
        assertEquals("+52155", V4MineInfo.phone("x", serverPhone = "52155"))
        assertEquals("+52155", V4MineInfo.phone("x", serverPhone = "+52155"))
        assertNull(V4MineInfo.phone("12345"))
        assertNull(V4MineInfo.phone("1234567890123456"))
        assertNull(V4MineInfo.phone("maria_lopez"))
        assertEquals("@maria", V4MineInfo.handle(" maria "))
        assertNull(V4MineInfo.handle(" "))
    }

    @Test
    fun formatBytes_matchesLegacyFormat() {
        assertEquals("0 B", v4FormatBytes(0))
        assertEquals("512.0 B", v4FormatBytes(512))
        assertEquals("1.5 KB", v4FormatBytes(1536))
        assertEquals("2.0 GB", v4FormatBytes(2L * 1024 * 1024 * 1024))
    }

    @Test
    fun initialRoute_mapsAccountPages() {
        assertEquals(V4StRoute.Root, v4SettingsInitialRoute(null))
        assertEquals(V4StRoute.Account(V4StAccountPage.LoginDevices), v4SettingsInitialRoute(V4StAccountPage.LoginDevices))
        // 011 T031：账号类子页也是 v4 页面（自己避让导航栏）。
        assertTrue(V4StRoute.Account(V4StAccountPage.Account).isV4)
        assertTrue(V4StRoute.FolderEdit(null).isV4)
        assertEquals("folder:new", V4StRoute.FolderEdit(null).key)
        assertEquals("folder-pick:true", V4StRoute.FolderPick(true).key)
    }

    // endregion
}
