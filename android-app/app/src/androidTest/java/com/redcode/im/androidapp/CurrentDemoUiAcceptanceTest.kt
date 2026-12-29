package com.redcode.im.androidapp

import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.click
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performScrollToIndex
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTextReplacement
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.ChatAPIEndpoint
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Before
import org.junit.Rule
import org.junit.Test

/** Live navigation and controlled message recovery for an authorized, signed-in demo fixture. */
class CurrentDemoUiAcceptanceTest {
    @get:Rule val composeRule = createAndroidComposeRule<MainActivity>()
    private var originalLanguage: AppLanguage? = null
    private lateinit var session: AuthSession

    @Before
    fun requireAuthorizedFixtureAndUseChinese() {
        require(InstrumentationRegistry.getArguments().getString("allowDemoWrites") == "true") {
            "Requires explicit allowDemoWrites=true for the existing dedicated demo fixture"
        }
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        session = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value) {
            "An existing signed-in demo session is required"
        }
        require(session.user.accountName.startsWith("a4grA", ignoreCase = true)) {
            "Only the dedicated A4 group-owner fixture is allowed"
        }
        val expectedAccount = requireNotNull(
            InstrumentationRegistry.getArguments().getString("expectedAccountName"),
        ) { "An exact expectedAccountName is required" }
        require(session.user.accountName.equals(expectedAccount, ignoreCase = true)) {
            "Signed-in account does not match the authorized fixture"
        }
        android.util.Log.i("DemoUiAcceptance", "Dedicated account: ${session.user.accountName}")
        val store = DataStoreUserPreferenceStore(context)
        runBlocking {
            originalLanguage = store.appLanguage.first()
            store.setAppLanguage(AppLanguage.SimplifiedChinese)
        }
        restartAtHome()
    }

    @After
    fun restoreLanguage() {
        val language = originalLanguage ?: return
        runBlocking {
            DataStoreUserPreferenceStore(InstrumentationRegistry.getInstrumentation().targetContext)
                .setAppLanguage(language)
        }
    }

    @Test
    fun existingOwnedGroupSubpagesRenderWithoutMutations() {
        val api = APIClient(RedCodeEnvironment(
            apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
            wsUrl = BuildConfig.REDCODE_WS_URL,
        ))
        val room = runBlocking {
            withTimeout(30_000) {
                HttpRoomRemoteDataSource(api).listRooms(session.tokens.accessToken)
                    .filter { it.name.startsWith("A4") && it.roomType == "group" }
                    .map { HttpRoomRemoteDataSource(api).getRoom(it.id, session.tokens.accessToken) }
                    .firstOrNull { it.ownerId == session.user.id && it.name.startsWith("A4") }
            }
        }
        requireNotNull(room) { "No existing A4 group owned by the signed-in fixture" }
        android.util.Log.i("DemoUiAcceptance", "Owned fixture room: ${room.id}")
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitFor("groups-screen")
        waitGone("groups-loading")
        composeRule.onNodeWithTag("group-list-panel")
            .performScrollToNode(hasTestTag("open-group-settings-${room.id}"))
        click("open-group-settings-${room.id}")
        waitFor("group-settings-screen")
        waitGone("group-settings-loading")
        captureGroup("group-settings-screen")
        composeRule.onNodeWithTag("group-page-refresh").performClick()
        waitGone("group-settings-loading")
        composeRule.onNodeWithText("群标识: ${room.id}").assertExists()

        listOf(
            "members" to "group-members-screen",
            "admins" to "group-admins-screen",
            "join-requests" to "group-join-requests-screen",
            "invite" to "group-invite-screen",
            "rules" to "group-rules-screen",
            "announcement" to "group-announcement-screen",
            "mutes" to "group-mutes-screen",
            "logs" to "group-operation-logs-screen",
            "report" to "group-report-screen",
        ).forEach { (entry, screen) ->
            composeRule.onNodeWithTag("group-open-$entry").performScrollTo().performClick()
            waitFor(screen)
            waitGone("group-page-loading")
            composeRule.onNodeWithTag("group-page-load-error").assertDoesNotExist()
            captureGroup(screen)
            click("group-subpage-back")
            waitFor("group-settings-screen")
            waitGone("group-settings-loading")
        }

        click("group-subpage-back")
        waitFor("groups-screen")
        click("groups-invitations")
        waitFor("group-invitations-screen")
        waitGone("group-invitations-loading")
        captureGroup("group-invitations-screen")
    }

    @Test
    fun ownedGroupClearPermissionAndMessageRecovery() {
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val roomId = requireNotNull(InstrumentationRegistry.getArguments().getString("fixtureRoomId")) {
            "An exact fixtureRoomId is required before modifying messages"
        }
        val room = runBlocking {
            withTimeout(30_000) {
                HttpRoomRemoteDataSource(api).getRoom(roomId, session.tokens.accessToken)
            }
        }
        require(room.id == roomId && room.ownerId == session.user.id && room.roomType == "group" && room.name.startsWith("A4")) {
            "Target must be the explicitly selected group owned by the dedicated fixture"
        }
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitGone("groups-loading")
        composeRule.onNodeWithTag("group-list-panel").performScrollToNode(hasTestTag("open-group-chat-${room.id}"))
        click("open-group-chat-${room.id}")
        waitFor("chat-detail")
        click("chat-actions-more")
        waitFor("chat-conversation-detail")
        composeRule.waitUntil(15_000) {
            runCatching { composeRule.onNodeWithTag("clear-history-action").assertIsEnabled() }.isSuccess
        }
        composeRule.onNodeWithTag("clear-history-action").performScrollTo().performClick()
        waitFor("clear-history-confirm")
        captureUiAlignmentEvidence("live-demo-clear-history-confirm")
        click("clear-history-confirm")
        waitGone("clear-history-confirm")
        runBlocking {
            withTimeout(15_000) {
                while (api.get<List<BackendChatMessage>>(ChatAPIEndpoint.messages(room.id), bearerToken = session.tokens.accessToken)
                        .any { !it.isDeleted }) {
                    kotlinx.coroutines.delay(300)
                }
            }
        }
        val message = "UI acceptance retained message"
        composeRule.onNodeWithTag("message-input").performTextInput(message)
        click("send-message")
        composeRule.waitUntil(15_000) {
            runCatching { composeRule.onNodeWithText(message).assertIsDisplayed() }.isSuccess
        }
        androidx.test.espresso.Espresso.closeSoftKeyboard()
        capture("chat-detail")
        restartAtHome()
    }

    @Test
    fun personalAndSettingsPagesRenderWithoutMutations() {
        openMine()
        capture("mine-screen")
        click("mine-profile")
        capture("profile-screen")

        openAccount()
        capture("account-security-screen")
        listOf(
            Triple("settings-login-devices", "login-devices-screen", "login-devices-loading"),
            Triple("settings-login-history", "login-history-screen", "login-history-loading"),
            Triple("settings-password", "password-screen", null),
            Triple("settings-blocked", "blocked-users-screen", "blocked-users-loading"),
        ).forEach { (entry, screen, loading) ->
            openAccount()
            composeRule.onNodeWithTag("account-security-list").performScrollToNode(hasTestTag(entry))
            click(entry)
            capture(screen, loading)
        }

        listOf(
            Triple("settings-chat", "chat-settings-screen", null),
            Triple("settings-language", "language-settings-screen", null),
            Triple("settings-version", "version-screen", "version-state-loading"),
            Triple("settings-feedback", "feedback-screen", null),
            Triple("settings-stickers", "my-stickers-screen", "my-stickers-loading"),
        ).forEach { (entry, screen, loading) ->
            openSettings()
            composeRule.onNodeWithTag("settings-list").performScrollToNode(hasTestTag(entry))
            click(entry)
            capture(screen, loading)
        }
        click("my-stickers-store")
        capture("sticker-store-screen", "sticker-store-loading")
        // An empty catalogue is a valid live result; do not install or fabricate packs.
        restartAtHome()
    }

    @Test
    fun temporaryLoginRecordsRealDeviceMetadataAndPreservesOriginalSession() {
        val password = requireNotNull(InstrumentationRegistry.getArguments().getString("fixturePassword")) {
            "A dedicated fixturePassword is required for the temporary login"
        }
        val environment = RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL)
        val original = com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource(APIClient(environment))
        val temporary = com.redcode.im.androidapp.di.AppContainer(
            environment = environment,
            useRemoteAuth = true,
            authSessionStore = com.redcode.im.androidapp.data.auth.InMemoryAuthSessionStore(),
        ).authRepository
        runBlocking {
            withTimeout(30_000) {
                val baseline = original.listAuthDevices(session.tokens.accessToken)
                val originalDevice = baseline.single { it.isCurrent }
                val temporarySession = temporary.login(session.user.accountName, password)
                var temporaryDeviceId: String? = null
                try {
                    val newDeviceId = deviceIdFromToken(temporarySession.tokens.accessToken)
                    require(newDeviceId != originalDevice.deviceId && baseline.none { it.deviceId == newDeviceId })
                    temporaryDeviceId = newDeviceId
                    val newDevice = temporary.listAuthDevices().single { it.isCurrent }
                    org.junit.Assert.assertEquals(newDeviceId, newDevice.deviceId)
                    org.junit.Assert.assertEquals("android", newDevice.platform)
                    org.junit.Assert.assertTrue(newDevice.deviceName.contains(android.os.Build.MODEL))
                    android.util.Log.i("DemoUiAcceptance", "Temporary device metadata: ${newDevice.deviceName} / ${newDevice.platform}")
                } finally {
                    kotlinx.coroutines.withContext(kotlinx.coroutines.NonCancellable) {
                        withTimeout(10_000) {
                            val cleanupId = temporaryDeviceId ?: temporary.listAuthDevices().single { it.isCurrent }.deviceId
                            require(cleanupId != originalDevice.deviceId && baseline.none { it.deviceId == cleanupId })
                            temporaryDeviceId = cleanupId
                            try {
                                temporary.revokeAuthDevice(cleanupId)
                            } catch (error: Exception) {
                                throw AssertionError("Temporary device cleanup failed: $cleanupId", error)
                            }
                        }
                    }
                }
                org.junit.Assert.assertEquals(session.user.id, original.me(session.tokens.accessToken).id)
                val after = original.listAuthDevices(session.tokens.accessToken)
                org.junit.Assert.assertTrue(after.any { it.deviceId == originalDevice.deviceId && it.revokedAt == null })
                org.junit.Assert.assertTrue(after.none { it.deviceId == temporaryDeviceId && it.revokedAt == null })
            }
        }
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val persisted = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        org.junit.Assert.assertEquals(session.user.id, persisted.user.id)
        org.junit.Assert.assertEquals(deviceIdFromToken(session.tokens.accessToken), deviceIdFromToken(persisted.tokens.accessToken))
        restartAtHome()
    }

    private fun deviceIdFromToken(token: String): String {
        val payload = android.util.Base64.decode(token.split('.')[1], android.util.Base64.URL_SAFE or android.util.Base64.NO_WRAP)
        return org.json.JSONObject(String(payload, Charsets.UTF_8)).getString("device_id").also { require(it.isNotBlank()) }
    }

    @Test
    fun ownedGroupOfflineRetryAndKeyboardRecovery() {
        require(InstrumentationRegistry.getArguments().getString("allowNetworkToggle") == "true")
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val wifiWasEnabled = networkSwitchEnabled("wifi_on")
        val dataWasEnabled = networkSwitchEnabled("mobile_data")
        require(wifiWasEnabled || dataWasEnabled) { "An initial network connection is required" }
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val roomId = requireNotNull(InstrumentationRegistry.getArguments().getString("fixtureRoomId"))
        val room = runBlocking { withTimeout(30_000) { HttpRoomRemoteDataSource(api).getRoom(roomId, session.tokens.accessToken) } }
        require(room.ownerId == session.user.id && room.roomType == "group" && room.name.startsWith("A4"))
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitGone("groups-loading")
        composeRule.onNodeWithTag("group-list-panel").performScrollToNode(hasTestTag("open-group-chat-$roomId"))
        click("open-group-chat-$roomId")
        waitFor("chat-detail")
        waitGone("initial-message-input-blocker")
        val text = "真机断网重试验收 ${System.currentTimeMillis()}"
        val messageMatcher = hasText(text) and !hasSetTextAction()
        val input = composeRule.onNodeWithTag("message-input")
        input.performTouchInput { click() }
        composeRule.waitUntil(10_000) {
            androidx.core.view.ViewCompat.getRootWindowInsets(composeRule.activity.window.decorView)
                ?.isVisible(androidx.core.view.WindowInsetsCompat.Type.ime()) == true
        }
        input.performTextInput(text)
        val send = composeRule.onNodeWithTag("send-message")
        send.assertIsDisplayed()
        val sendBottom = send.fetchSemanticsNode().boundsInWindow.bottom
        composeRule.runOnIdle {
            val decor = composeRule.activity.window.decorView
            val frame = android.graphics.Rect().also(decor::getWindowVisibleDisplayFrame)
            val location = IntArray(2).also(decor::getLocationOnScreen)
            org.junit.Assert.assertTrue(sendBottom + location[1] <= frame.bottom)
        }
        captureUiAlignmentEvidence("live-demo-chat-real-ime")
        var retryTag: String? = null
        try {
            shellOutput("svc wifi disable")
            shellOutput("svc data disable")
            composeRule.waitUntil(20_000) { validatedNetworkState() == null }
            send.performTouchInput { click() }
            androidx.test.espresso.Espresso.closeSoftKeyboard()
            composeRule.waitUntil(30_000) { composeRule.onAllNodes(messageMatcher).fetchSemanticsNodes().isNotEmpty() }
            composeRule.onNode(messageMatcher).assertIsDisplayed()
            val bubbleTag = generateSequence(composeRule.onNode(messageMatcher).fetchSemanticsNode()) { it.parent }
                .mapNotNull { it.config.getOrNull(SemanticsProperties.TestTag) }
                .first { it.startsWith("message-bubble-local-") }
            retryTag = "resend-message-${bubbleTag.removePrefix("message-bubble-")}"
            composeRule.waitUntil(60_000) { composeRule.onAllNodesWithTag(requireNotNull(retryTag)).fetchSemanticsNodes().isNotEmpty() }
            composeRule.onNodeWithTag(retryTag).assertIsDisplayed()
            composeRule.onNodeWithText(context.getString(com.redcode.im.androidapp.R.string.network_unstable)).assertExists()
            captureUiAlignmentEvidence("live-demo-chat-offline-failed")
        } finally {
            restoreNetworkSwitches(wifiWasEnabled, dataWasEnabled)
        }
        composeRule.waitUntil(30_000) {
            validatedNetworkState() == true
        }
        composeRule.onNodeWithTag(requireNotNull(retryTag)).performClick()
        android.util.Log.i("DemoUiAcceptance", "Retry submitted for the exact failed message")
        runBlocking {
            withTimeout(30_000) {
                while (true) {
                    val count = try {
                        api.get<List<BackendChatMessage>>(ChatAPIEndpoint.messages(roomId), bearerToken = session.tokens.accessToken)
                            .count { it.content == text && it.senderId == session.user.id }
                    } catch (error: java.io.IOException) {
                        composeRule.mainClock.advanceTimeBy(300)
                        kotlinx.coroutines.delay(300)
                        continue
                    }
                    android.util.Log.i("DemoUiAcceptance", "Retried message server count: $count")
                    require(count <= 1) { "Retry duplicated the message" }
                    if (count == 1) break
                    composeRule.mainClock.advanceTimeBy(300)
                    kotlinx.coroutines.delay(300)
                }
            }
        }
        composeRule.waitUntil(15_000) { composeRule.onAllNodesWithTag(requireNotNull(retryTag)).fetchSemanticsNodes().isEmpty() }
        org.junit.Assert.assertEquals("", input.fetchSemanticsNode().config[SemanticsProperties.EditableText].text)
        composeRule.onNodeWithText(context.getString(com.redcode.im.androidapp.R.string.network_unstable)).assertDoesNotExist()
        android.util.Log.i("DemoUiAcceptance", "Retried message persisted once and failed state cleared")
        captureUiAlignmentEvidence("live-demo-chat-retry-restored")
        val persisted = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        org.junit.Assert.assertEquals(deviceIdFromToken(session.tokens.accessToken), deviceIdFromToken(persisted.tokens.accessToken))
    }

    private fun shellOutput(command: String): String =
        android.os.ParcelFileDescriptor.AutoCloseInputStream(
            InstrumentationRegistry.getInstrumentation().uiAutomation.executeShellCommand(command),
        ).bufferedReader().use { it.readText() }

    private fun networkSwitchEnabled(key: String): Boolean {
        val value = shellOutput("settings get global $key").trim()
        require(value == "0" || value == "1") { "Unknown initial network setting: $key" }
        return value == "1"
    }

    private fun restoreNetworkSwitches(wifiEnabled: Boolean, dataEnabled: Boolean) {
        val results = listOf(
            runCatching { shellOutput("svc wifi ${if (wifiEnabled) "enable" else "disable"}") },
            runCatching { shellOutput("svc data ${if (dataEnabled) "enable" else "disable"}") },
        )
        val errors = results.mapNotNull { it.exceptionOrNull() }
        if (errors.isNotEmpty()) throw AssertionError("Network restoration failed", errors.first()).also {
            errors.drop(1).forEach(it::addSuppressed)
        }
        composeRule.waitUntil(20_000) {
            networkSwitchEnabled("wifi_on") == wifiEnabled && networkSwitchEnabled("mobile_data") == dataEnabled
        }
    }

    private fun validatedNetworkState(): Boolean? {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.uiAutomation.adoptShellPermissionIdentity(android.Manifest.permission.ACCESS_NETWORK_STATE)
        return try {
            val connectivity = instrumentation.targetContext.getSystemService(android.net.ConnectivityManager::class.java)
            connectivity.activeNetwork?.let { network ->
                connectivity.getNetworkCapabilities(network)?.hasCapability(android.net.NetworkCapabilities.NET_CAPABILITY_VALIDATED) == true
            }
        } finally {
            instrumentation.uiAutomation.dropShellPermissionIdentity()
        }
    }

    @Test
    fun isolatedGroupRulesAndMutePersistAndCleanUp() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val remote = HttpRoomRemoteDataSource(api)
        val token = session.tokens.accessToken
        val friend = runBlocking { withTimeout(30_000) {
            com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource(api).fetchFriends(token)
                .single { it.user.username?.startsWith("a4grB", ignoreCase = true) == true }
        } }
        val room = runBlocking { withTimeout(30_000) {
            remote.createGroup("A4 交互验收 ${System.currentTimeMillis()}", "本轮可清理测试群", listOf(friend.user.id), token)
        } }
        android.util.Log.i("DemoUiAcceptance", "Temporary group: ${room.id}")
        fun rules() = runBlocking { withTimeout(10_000) { remote.listRules(room.id, token) } }
        fun awaitRule(predicate: (List<com.redcode.im.androidapp.data.rooms.BackendGroupRule>) -> Boolean) {
            runBlocking { withTimeout(20_000) {
                while (!predicate(remote.listRules(room.id, token))) kotlinx.coroutines.delay(300)
            } }
        }
        fun openPage(entry: String, screen: String) {
            composeRule.onNodeWithTag("group-open-$entry").performScrollTo().performClick()
            waitFor(screen)
            waitGone("group-page-loading")
            composeRule.onNodeWithTag("group-page-load-error").assertDoesNotExist()
        }
        try {
            require(room.ownerId == session.user.id)
            restartAtHome()
            composeRule.onNodeWithText("联系人").performClick()
            click("contacts-groups")
            waitGone("groups-loading")
            composeRule.onNodeWithTag("group-list-panel").performScrollToNode(hasTestTag("open-group-settings-${room.id}"))
            click("open-group-settings-${room.id}")
            waitGone("group-settings-loading")
            openPage("rules", "group-rules-screen")
            listOf("第一条规则" to "请友善沟通", "第二条规则" to "请勿重复刷屏").forEach { (title, content) ->
                composeRule.onNodeWithTag("group-rule-title-input").performScrollTo().performTextReplacement(title)
                composeRule.onNodeWithTag("group-rule-content-input").performScrollTo().performTextReplacement(content)
                androidx.test.espresso.Espresso.closeSoftKeyboard()
                composeRule.onNodeWithTag("group-rule-add").performScrollTo().performClick()
                awaitRule { list -> list.any { it.title == title && it.content == content } }
            }
            val first = rules().single { it.title == "第一条规则" }
            val second = rules().single { it.title == "第二条规则" }
            composeRule.onNodeWithTag("group-rule-edit-${first.id}").performScrollTo().performClick()
            composeRule.onNodeWithTag("group-rule-content-input").performScrollTo().performTextReplacement("请友善沟通，尊重不同意见")
            androidx.test.espresso.Espresso.closeSoftKeyboard()
            composeRule.onNodeWithTag("group-rule-add").performScrollTo().performClick()
            awaitRule { list -> list.any { it.id == first.id && it.content == "请友善沟通，尊重不同意见" } }
            composeRule.onNodeWithTag("group-rule-up-${second.id}").performScrollTo().performClick()
            awaitRule { list -> list.sortedBy { it.orderIndex }.map { it.id } == listOf(second.id, first.id) }
            composeRule.onNodeWithTag("group-rule-toggle-${first.id}").performScrollTo().performClick()
            awaitRule { list -> list.any { it.id == first.id && !it.isActive } }
            click("group-subpage-back")
            waitGone("group-settings-loading")
            openPage("rules", "group-rules-screen")
            composeRule.onNodeWithText("请友善沟通，尊重不同意见").performScrollTo().assertIsDisplayed()
            captureUiAlignmentEvidence("live-demo-group-rules-content")
            click("group-subpage-back")
            waitGone("group-settings-loading")
            openPage("mutes", "group-mutes-screen")
            composeRule.onNodeWithTag("group-mute-member-${friend.user.id}").performScrollTo().performClick()
            composeRule.onNodeWithText("禁言 2 小时").performClick()
            runBlocking { withTimeout(20_000) {
                while (remote.listMutes(room.id, token).none { it.userId == friend.user.id && it.isActive && it.muteDurationHours == 2 })
                    kotlinx.coroutines.delay(300)
            } }
            waitFor("group-unmute-${friend.user.id}")
            composeRule.waitUntil(20_000) { composeRule.onAllNodesWithText(context.getString(R.string.submitting)).fetchSemanticsNodes().isEmpty() }
            composeRule.onNodeWithText("Android 管理端操作").assertDoesNotExist()
            composeRule.onNodeWithText(context.getString(R.string.mute_member)).assertDoesNotExist()
            org.junit.Assert.assertTrue(composeRule.onAllNodesWithText("禁言至", substring = true).fetchSemanticsNodes().isNotEmpty())
            captureUiAlignmentEvidence("live-demo-group-mute-two-hours")
            click("group-unmute-${friend.user.id}")
            runBlocking { withTimeout(20_000) {
                while (remote.listMutes(room.id, token).any { it.userId == friend.user.id && it.isActive }) kotlinx.coroutines.delay(300)
            } }
            click("group-subpage-back")
            waitGone("group-settings-loading")
            openPage("logs", "group-operation-logs-screen")
            composeRule.waitUntil(20_000) { composeRule.onAllNodesWithText(context.getString(R.string.submitting)).fetchSemanticsNodes().isEmpty() }
            org.junit.Assert.assertTrue(composeRule.onAllNodesWithText("成员：A4 群聊成员", substring = true).fetchSemanticsNodes().isNotEmpty())
            org.junit.Assert.assertTrue(composeRule.onAllNodesWithText("规则：第一条规则", substring = true).fetchSemanticsNodes().isNotEmpty())
            captureUiAlignmentEvidence("live-demo-group-logs-content")
        } finally {
            runBlocking(kotlinx.coroutines.NonCancellable) { withTimeout(20_000) {
                require(remote.getRoom(room.id, token).ownerId == session.user.id)
                remote.dissolveRoom(room.id, token)
                org.junit.Assert.assertTrue(remote.listRooms(token).none { it.id == room.id })
            } }
        }
        restartAtHome()
    }

    @Test
    fun isolatedAdministratorTransferReturnsOwnershipAndPreservesSession() {
        val password = requireNotNull(InstrumentationRegistry.getArguments().getString("fixturePassword"))
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val remote = HttpRoomRemoteDataSource(api)
        val auth = com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource(api, "A4 transfer acceptance", "android")
        val token = session.tokens.accessToken
        val friend = runBlocking { withTimeout(30_000) {
            com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource(api).fetchFriends(token)
                .single { it.user.username?.startsWith("a4grB", ignoreCase = true) == true }
        } }
        val memberSession = runBlocking { withTimeout(30_000) { auth.login(requireNotNull(friend.user.username), password) } }
        try {
            require(memberSession.user.id == friend.user.id && memberSession.user.id != session.user.id)
            val room = runBlocking { withTimeout(30_000) {
                remote.createGroup("A4 转让验收 ${System.currentTimeMillis()}", "本轮可清理转让群", listOf(friend.user.id), token)
            } }
            android.util.Log.i("DemoUiAcceptance", "Temporary transfer group: ${room.id}")
            try {
                require(room.ownerId == session.user.id)
                restartAtHome()
                composeRule.onNodeWithText("联系人").performClick()
                click("contacts-groups")
                waitGone("groups-loading")
                composeRule.onNodeWithTag("group-list-panel").performScrollToNode(hasTestTag("open-group-settings-${room.id}"))
                click("open-group-settings-${room.id}")
                waitGone("group-settings-loading")
                composeRule.onNodeWithTag("group-open-admins").performScrollTo().performClick()
                waitGone("group-page-loading")
                composeRule.onNodeWithTag("group-appoint-admin-${friend.user.id}").performScrollTo().performClick()
                runBlocking { withTimeout(20_000) {
                    while (remote.listAdmins(room.id, token).none { it.adminId == friend.user.id }) kotlinx.coroutines.delay(300)
                } }
                composeRule.onNodeWithTag("group-transfer-${friend.user.id}").performScrollTo().performClick()
                composeRule.onNodeWithText("取消").performClick()
                org.junit.Assert.assertEquals(session.user.id, runBlocking { remote.getRoom(room.id, token).ownerId })
                composeRule.onNodeWithTag("group-transfer-${friend.user.id}").performScrollTo().performClick()
                composeRule.onNodeWithText("确认").performClick()
                runBlocking { withTimeout(20_000) {
                    while (remote.getRoom(room.id, memberSession.token).ownerId != friend.user.id) kotlinx.coroutines.delay(300)
                } }
                composeRule.waitUntil(15_000) {
                    composeRule.onAllNodesWithTag("group-transfer-${friend.user.id}").fetchSemanticsNodes().isEmpty()
                }
                captureUiAlignmentEvidence("live-demo-group-owner-transferred")
                runBlocking { withTimeout(20_000) { remote.transferOwner(room.id, session.user.id, memberSession.token) } }
                org.junit.Assert.assertEquals(session.user.id, runBlocking { remote.getRoom(room.id, token).ownerId })
            } finally {
                runBlocking(kotlinx.coroutines.NonCancellable) { withTimeout(20_000) {
                    val owner = remote.getRoom(room.id, memberSession.token).ownerId
                    require(owner == session.user.id || owner == friend.user.id)
                    if (owner == friend.user.id) remote.transferOwner(room.id, session.user.id, memberSession.token)
                    require(remote.getRoom(room.id, token).ownerId == session.user.id)
                    remote.dissolveRoom(room.id, token)
                    org.junit.Assert.assertTrue(remote.listRooms(token).none { it.id == room.id })
                } }
            }
        } finally {
            runBlocking(kotlinx.coroutines.NonCancellable) { withTimeout(10_000) {
                val newDeviceId = deviceIdFromToken(memberSession.token)
                require(newDeviceId != deviceIdFromToken(token))
                auth.revokeAuthDevice(memberSession.token, newDeviceId)
            } }
        }
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val persisted = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        org.junit.Assert.assertEquals(deviceIdFromToken(token), deviceIdFromToken(persisted.tokens.accessToken))
        restartAtHome()
    }

    @Test
    fun isolatedOperationLogsLoadTwoPagesWithoutMissingRows() {
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val remote = HttpRoomRemoteDataSource(api)
        val token = session.tokens.accessToken
        val marker = System.currentTimeMillis().toString()
        val friend = runBlocking { withTimeout(20_000) {
            com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource(api).fetchFriends(token)
                .single { it.user.username?.startsWith("a4grB", ignoreCase = true) == true }
        } }
        val room = runBlocking { withTimeout(30_000) {
            remote.createGroup("A4 分页验收 $marker", "本轮可清理分页群", listOf(friend.user.id), token)
        } }
        try {
            val ruleIds = runBlocking { withTimeout(90_000) {
                (1..23).map { index ->
                    remote.createRule(room.id, "分页规则 $marker $index", "本轮分页验证 $index", token).id
                }.toSet()
            } }
            val pages = runBlocking { withTimeout(30_000) {
                remote.listOperationLogs(room.id, 20, 0, token) to remote.listOperationLogs(room.id, 20, 20, token)
            } }
            org.junit.Assert.assertEquals(20, pages.first.size)
            org.junit.Assert.assertTrue(pages.second.isNotEmpty() && pages.second.size < 20)
            val expected = pages.first + pages.second
            org.junit.Assert.assertEquals(expected.size, expected.map { it.id }.toSet().size)
            org.junit.Assert.assertEquals(ruleIds, expected.filter { it.operationType == "create_rule" }.mapNotNull { it.toDomain().ruleId }.toSet())
            android.util.Log.i("DemoUiAcceptance", "Static log pages: ${pages.first.size} + ${pages.second.size}")
            openTemporaryOwnedGroup(room.id)
            composeRule.onNodeWithTag("group-open-logs").performScrollTo().performClick()
            waitGone("group-page-loading")
            val list = composeRule.onNodeWithTag("group-logs-list")
            pages.first.forEach { log ->
                list.performScrollToNode(hasTestTag("group-log-${log.id}"))
                composeRule.onNodeWithTag("group-log-${log.id}").assertIsDisplayed()
            }
            list.performScrollToNode(hasTestTag("group-logs-load-more"))
            composeRule.onNodeWithTag("group-logs-load-more").assertIsEnabled().performClick()
            composeRule.waitUntil(20_000) {
                composeRule.onAllNodesWithTag("group-logs-load-more").fetchSemanticsNodes().isEmpty()
            }
            // Lazy rows are virtualized: visit every expected ID, rather than counting visible nodes.
            expected.forEach { log ->
                list.performScrollToNode(hasTestTag("group-log-${log.id}"))
                composeRule.onNodeWithTag("group-log-${log.id}").assertIsDisplayed()
            }
            list.performScrollToIndex(expected.lastIndex)
            composeRule.onNodeWithTag("group-log-${expected.last().id}").assertIsDisplayed()
            composeRule.onNodeWithTag("group-logs-error").assertDoesNotExist()
            composeRule.onNodeWithTag("group-logs-load-more").assertDoesNotExist()
            captureUiAlignmentEvidence("live-demo-group-logs-second-page")
            org.junit.Assert.assertEquals(expected.map { it.id }, runBlocking {
                withTimeout(20_000) { remote.listOperationLogs(room.id, 100, 0, token).map { it.id } }
            })
        } finally {
            dissolveTemporaryOwnedGroup(remote, room.id)
        }
        restartAtHome()
    }

    @Test
    fun isolatedJoinRequestRejectReapplyApproveAndJoinPreservesSession() {
        val password = requireNotNull(InstrumentationRegistry.getArguments().getString("fixturePassword"))
        val expectedApplicant = requireNotNull(InstrumentationRegistry.getArguments().getString("expectedApplicantAccountName"))
        val api = APIClient(RedCodeEnvironment(BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL))
        val remote = HttpRoomRemoteDataSource(api)
        val auth = com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource(api, "A4 join acceptance", "android")
        val token = session.tokens.accessToken
        val friend = runBlocking { withTimeout(30_000) {
            com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource(api).fetchFriends(token)
                .single { it.user.username?.startsWith("a4grB", ignoreCase = true) == true }
        } }
        android.util.Log.i("DemoUiAcceptance", "Dedicated applicant: ${friend.user.username}")
        require(friend.user.username.equals(expectedApplicant, ignoreCase = true))
        val applicant = runBlocking { withTimeout(30_000) { auth.login(requireNotNull(friend.user.username), password) } }
        try {
            require(applicant.user.id == friend.user.id && applicant.user.id != session.user.id)
            val room = runBlocking { withTimeout(30_000) {
                remote.createGroup("A4 审批验收 ${System.currentTimeMillis()}", "本轮可清理审批群", listOf(friend.user.id), token)
            } }
            try {
                val request = runBlocking { withTimeout(30_000) {
                    remote.removeMember(room.id, friend.user.id, token)
                    remote.updateGroupSettings(room.id, com.redcode.im.androidapp.data.rooms.UpdateGroupSettingsRequest(joinApprovalRequired = true), token)
                    org.junit.Assert.assertFalse(remote.listMembers(room.id, token).any { it.userId == friend.user.id })
                    remote.createJoinRequest(room.id, "首次申请：请求加入测试群", applicant.token)
                } }
                val joinEndpoint = com.redcode.im.androidapp.network.APIEndpoint(com.redcode.im.androidapp.network.HTTPMethod.POST, "/rooms/${room.id}/join")
                val blocked = runBlocking { withTimeout(20_000) {
                    runCatching { api.sendNoResponse(joinEndpoint, applicant.token) }.exceptionOrNull()
                } }
                org.junit.Assert.assertEquals(403, (blocked as? com.redcode.im.androidapp.network.NetworkFailure)?.statusCode)
                openTemporaryOwnedGroup(room.id)
                composeRule.onNodeWithTag("group-open-join-requests").performScrollTo().performClick()
                waitGone("group-page-loading")
                composeRule.onNodeWithText("首次申请：请求加入测试群").assertIsDisplayed()
                composeRule.onNodeWithTag("group-reject-request-${request.id}").performScrollTo().performClick()
                awaitJoinRequestStatus(remote, room.id, request.id, com.redcode.im.androidapp.core.model.JoinRequestStatus.Rejected)
                composeRule.waitUntil(20_000) { composeRule.onAllNodesWithText("已拒绝").fetchSemanticsNodes().isNotEmpty() }
                waitUntilGroupSubmissionEnds()
                captureUiAlignmentEvidence("live-demo-group-request-rejected")
                val renewed = runBlocking { withTimeout(20_000) {
                    remote.createJoinRequest(room.id, "再次申请：已阅读群规", applicant.token)
                } }
                org.junit.Assert.assertEquals(request.id, renewed.id)
                org.junit.Assert.assertEquals(com.redcode.im.androidapp.core.model.JoinRequestStatus.Pending, renewed.toDomain().status)
                org.junit.Assert.assertNull(renewed.reviewerId)
                openTemporaryOwnedGroup(room.id)
                composeRule.onNodeWithTag("group-open-join-requests").performScrollTo().performClick()
                waitGone("group-page-loading")
                composeRule.onNodeWithText("再次申请：已阅读群规").assertIsDisplayed()
                composeRule.onNodeWithTag("group-accept-request-${request.id}").performScrollTo().performClick()
                awaitJoinRequestStatus(remote, room.id, request.id, com.redcode.im.androidapp.core.model.JoinRequestStatus.Approved)
                composeRule.waitUntil(20_000) { composeRule.onAllNodesWithText("已同意").fetchSemanticsNodes().isNotEmpty() }
                waitUntilGroupSubmissionEnds()
                captureUiAlignmentEvidence("live-demo-group-request-approved")
                runBlocking { withTimeout(30_000) {
                    org.junit.Assert.assertFalse(remote.listMembers(room.id, token).any { it.userId == friend.user.id })
                    api.sendNoResponse(joinEndpoint, applicant.token)
                    api.sendNoResponse(joinEndpoint, applicant.token)
                    val members = remote.listMembers(room.id, token)
                    org.junit.Assert.assertEquals(2, members.size)
                    org.junit.Assert.assertEquals(1, members.count { it.userId == friend.user.id })
                } }
                openTemporaryOwnedGroup(room.id)
                composeRule.onNodeWithTag("group-open-members").performScrollTo().performClick()
                waitGone("group-page-loading")
                composeRule.onNodeWithTag("group-members-remove-mode").performClick()
                composeRule.onNodeWithTag("group-remove-member-${friend.user.id}").performScrollTo().assertIsDisplayed()
                composeRule.onNodeWithText("A4 群聊成员").assertIsDisplayed()
                captureUiAlignmentEvidence("live-demo-group-request-member-joined")
            } finally {
                dissolveTemporaryOwnedGroup(remote, room.id)
            }
        } finally {
            try {
                runBlocking(kotlinx.coroutines.NonCancellable) { withTimeout(10_000) {
                    val newDeviceId = deviceIdFromToken(applicant.token)
                    require(newDeviceId != deviceIdFromToken(token))
                    auth.revokeAuthDevice(applicant.token, newDeviceId)
                } }
            } finally {
                assertOriginalSessionPreserved()
            }
        }
        restartAtHome()
    }

    private fun waitUntilGroupSubmissionEnds() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        composeRule.waitUntil(20_000) { composeRule.onAllNodesWithText(context.getString(R.string.submitting)).fetchSemanticsNodes().isEmpty() }
    }

    private fun assertOriginalSessionPreserved() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val persisted = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        org.junit.Assert.assertEquals(session.user.id, persisted.user.id)
        org.junit.Assert.assertEquals(deviceIdFromToken(session.tokens.accessToken), deviceIdFromToken(persisted.tokens.accessToken))
    }

    private fun awaitJoinRequestStatus(remote: HttpRoomRemoteDataSource, roomId: String, requestId: String, expected: com.redcode.im.androidapp.core.model.JoinRequestStatus) {
        runBlocking { withTimeout(20_000) {
            while (remote.listJoinRequests(roomId, session.tokens.accessToken).single { it.id == requestId }.toDomain().status != expected) {
                composeRule.mainClock.advanceTimeBy(300)
                kotlinx.coroutines.delay(300)
            }
        } }
    }

    private fun openTemporaryOwnedGroup(roomId: String) {
        restartAtHome()
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitGone("groups-loading")
        composeRule.onNodeWithTag("group-list-panel").performScrollToNode(hasTestTag("open-group-settings-$roomId"))
        click("open-group-settings-$roomId")
        waitGone("group-settings-loading")
    }

    private fun dissolveTemporaryOwnedGroup(remote: HttpRoomRemoteDataSource, roomId: String) {
        runBlocking(kotlinx.coroutines.NonCancellable) { withTimeout(20_000) {
            val token = session.tokens.accessToken
            require(remote.getRoom(roomId, token).ownerId == session.user.id)
            remote.dissolveRoom(roomId, token)
            org.junit.Assert.assertTrue(remote.listRooms(token).none { it.id == roomId })
        } }
    }

    @Test
    fun remainingContactsAndSettingsPagesRenderWithoutMutations() {
        val api = APIClient(RedCodeEnvironment(
            apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
            wsUrl = BuildConfig.REDCODE_WS_URL,
        ))
        val friend = runBlocking {
            withTimeout(30_000) {
                com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource(api)
                    .fetchFriends(session.tokens.accessToken)
                    .firstOrNull { it.user.username?.startsWith("a4grB", ignoreCase = true) == true }
            }
        }
        requireNotNull(friend) { "The existing dedicated A4 friend fixture is required" }

        restartAtHome()
        composeRule.onNodeWithText("联系人").performClick()
        waitFor("contacts-screen")
        composeRule.onNodeWithTag("contacts-list")
            .performScrollToNode(hasTestTag("contact-row-${friend.user.id}"))
        waitFor("contact-row-${friend.user.id}")
        composeRule.onNodeWithTag("contacts-error").assertDoesNotExist()
        capture("contacts-screen")
        click("contact-row-${friend.user.id}")
        capture("contact-profile-screen")
        composeRule.onNodeWithTag("contact-profile-remark").performScrollTo().performClick()
        capture("contact-remark-sheet")
        composeRule.onNodeWithText("取消").performClick()
        waitGone("contact-remark-sheet")
        waitFor("contact-profile-screen")
        composeRule.onNodeWithTag("contact-profile-report").performScrollTo().performClick()
        capture("contact-report-screen")

        restartAtHome()
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-requests")
        capture("friend-requests-screen", "friend-requests-loading")
        composeRule.onNodeWithTag("friend-requests-error").assertDoesNotExist()
        click("friend-request-tab-outgoing")
        waitGone("friend-requests-loading")
        captureUiAlignmentEvidence("live-demo-friend-requests-outgoing")
        // Existing requests may be empty; do not send, accept, decline, or withdraw any.

        restartAtHome()
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-add")
        capture("add-friend-screen", "add-friend-loading")

        openMine()
        composeRule.onNodeWithTag("mine-screen").performScrollToNode(hasTestTag("mine-favorites"))
        click("mine-favorites")
        capture("favorites-screen", "favorites-loading")
        composeRule.onNodeWithTag("favorites-error").assertDoesNotExist()
        // Capture the live list or empty state without opening possibly deleted message targets.

        restartAtHome()
        click("chat-search")
        capture("global-search-screen")
        composeRule.onNodeWithTag("global-search-input").assertIsDisplayed()

        openSettings()
        capture("settings-screen")
        openAccount()
        composeRule.onNodeWithTag("account-security-list")
            .performScrollToNode(hasTestTag("settings-deactivate"))
        click("settings-deactivate")
        capture("deactivate-screen")
        composeRule.onNodeWithTag("deactivate-confirmation-dialog").assertDoesNotExist()
        // Inspect only: do not enter confirmation, select agreement, or tap submit.

        listOf("mine-user-agreement", "mine-privacy-policy").forEach { entry ->
            openMine()
            composeRule.onNodeWithTag("mine-screen").performScrollToNode(hasTestTag(entry))
            click(entry)
            waitFor("legal-document-screen")
            composeRule.waitUntil(30_000) {
                composeRule.onAllNodesWithTag("legal-document-body").fetchSemanticsNodes().isNotEmpty() ||
                    composeRule.onAllNodesWithTag("legal-document-retry").fetchSemanticsNodes().isNotEmpty()
            }
            composeRule.onAllNodesWithTag("legal-document-app-bar").assertCountEquals(1)
            if (composeRule.onAllNodesWithTag("legal-document-retry").fetchSemanticsNodes().isNotEmpty()) {
                android.util.Log.i("DemoUiAcceptance", "$entry: live document unavailable; captured error state only")
            }
            captureUiAlignmentEvidence("live-demo-$entry")
            click("legal-document-back")
            waitFor("mine-screen")
            composeRule.onNodeWithTag("legal-document-screen").assertDoesNotExist()
        }
        restartAtHome()
    }

    private fun openMine() {
        restartAtHome()
        composeRule.onNodeWithText("我的").performClick()
        waitFor("mine-screen")
    }

    private fun openSettings() {
        // v4 导航外壳：设置是独立 Tab（原“我的 → 设置”）。
        restartAtHome()
        click("bottom-tab-Settings")
        waitFor("settings-screen")
    }

    private fun openAccount() {
        openSettings()
        click("settings-account")
        waitFor("account-security-screen")
    }

    private fun restartAtHome() {
        composeRule.activityRule.scenario.recreate()
        waitFor("chat-list")
        composeRule.runOnIdle {
            val window = composeRule.activity.window
            // v4 外壳：Tab 根页状态栏图标随 v4 主题；默认主题模式为跟随系统。
            val night =
                (composeRule.activity.resources.configuration.uiMode and android.content.res.Configuration.UI_MODE_NIGHT_MASK) ==
                    android.content.res.Configuration.UI_MODE_NIGHT_YES
            org.junit.Assert.assertEquals(
                "Status-bar icons must follow the v4 shell theme on tab roots",
                !night,
                androidx.core.view.WindowCompat.getInsetsController(window, window.decorView)
                    .isAppearanceLightStatusBars,
            )
        }
    }

    private fun click(tag: String) {
        waitFor(tag)
        composeRule.onNodeWithTag(tag).performClick()
    }

    private fun waitFor(tag: String) {
        composeRule.waitUntil(30_000) {
            composeRule.onAllNodesWithTag(tag).fetchSemanticsNodes().isNotEmpty()
        }
        composeRule.waitForIdle()
        composeRule.onNodeWithTag(tag).assertIsDisplayed()
    }

    private fun waitGone(tag: String) {
        composeRule.waitForIdle()
        composeRule.waitUntil(30_000) {
            composeRule.onAllNodesWithTag(tag).fetchSemanticsNodes().isEmpty()
        }
    }

    @Test
    fun joinEntryOpensAndInvalidIdReturnsWithoutChangingSession() {
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitFor("groups-screen")
        click("groups-join")
        waitFor("group-join-screen")
        composeRule.onNodeWithTag("group-join-id").performTextInput("invalid")
        click("group-join-refresh")
        composeRule.onNodeWithText("请输入有效的群标识").assertExists()
        captureUiAlignmentEvidence("live-demo-group-join-invalid")
        click("group-join-back")
        waitFor("groups-screen")
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val after = requireNotNull(SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value)
        org.junit.Assert.assertEquals(session.user.id, after.user.id)
        org.junit.Assert.assertEquals(deviceIdFromToken(session.tokens.accessToken), deviceIdFromToken(after.tokens.accessToken))
    }

    @Test
    fun existingMembershipLookupOpensActualGroupChat() {
        val remote = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment(
            BuildConfig.REDCODE_API_BASE_URL, BuildConfig.REDCODE_WS_URL,
        )))
        val room = runBlocking { withTimeout(30_000) {
            remote.listRooms(session.tokens.accessToken)
                .filter { it.roomType == "group" && it.name.startsWith("A4") }
                .map { remote.getRoom(it.id, session.tokens.accessToken) }
                .first { it.ownerId == session.user.id }
        } }
        composeRule.onNodeWithText("联系人").performClick()
        click("contacts-groups")
        waitFor("groups-screen")
        click("groups-join")
        composeRule.onNodeWithTag("group-join-id").performTextInput(room.id)
        click("group-join-refresh")
        waitFor("group-join-action")
        composeRule.onNodeWithText("你已加入该群聊").assertIsDisplayed()
        composeRule.onNodeWithText("打开群聊").performClick()
        waitFor("chat-detail")
        composeRule.onNodeWithText(room.name).assertIsDisplayed()
        captureUiAlignmentEvidence("live-demo-join-existing-member-chat")
        assertOriginalSessionPreserved()
        restartAtHome()
    }

    private fun capture(screen: String, loading: String? = null) {
        waitFor(screen)
        loading?.let(::waitGone)
        listOf(
            "login-devices-error", "login-history-error", "blocked-users-error",
            "version-check-error", "my-stickers-error", "sticker-store-error",
        ).forEach { composeRule.onNodeWithTag(it).assertDoesNotExist() }
        captureUiAlignmentEvidence("live-demo-$screen")
    }

    private fun captureGroup(screen: String) {
        composeRule.onAllNodesWithTag("group-subpage-toolbar").assertCountEquals(1)
        capture(screen)
    }
}
