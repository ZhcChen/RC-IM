package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onAllNodesWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTextClearance
import androidx.compose.ui.test.performTextInput
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Assume.assumeTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import java.io.File

/** Explicit opt-in; preserves existing accounts, relationships, history and notification settings. */
class DemoTwoDeviceChatLiveTest {
    @get:Rule val compose = createAndroidComposeRule<MainActivity>()
    private val args get() = InstrumentationRegistry.getArguments()
    private val context get() = InstrumentationRegistry.getInstrumentation().targetContext
    private var originalLanguage: AppLanguage? = null
    private var originalSession: AuthSession? = null
    private var expectedOwnAccount: String? = null

    private fun session(): AuthSession? = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value
    private fun argument(key: String): String = requireNotNull(args.getString(key)?.takeIf { it.isNotBlank() }) { "缺少参数 $key" }

    @Before fun requireFixtureAndPrepareLanguage() {
        assumeTrue("仅显式演示双机验收启用", args.getString("allowDemoWrites") == "true")
        val role = argument("role")
        require(role == "a" || role == "b") { "role 必须为 a 或 b" }
        val accountA = argument("accountA")
        val accountB = argument("accountB")
        require(accountA.startsWith("a4gra", ignoreCase = true) && accountB.startsWith("a4grb", ignoreCase = true))
        require(!accountA.equals(accountB, ignoreCase = true)) { "双机必须使用不同专用账号" }
        require(BuildConfig.REDCODE_API_BASE_URL.trimEnd('/') == argument("expectedApiBaseUrl").trimEnd('/')) { "APK API 与本轮演示 API 不匹配" }
        val runId = argument("runId")
        require(runId.matches(Regex("[A-Za-z0-9_-]{8,80}"))) { "runId 必须为本轮唯一标记" }
        val markerA = argument("markerA")
        val markerB = argument("markerB")
        require(markerA != markerB && markerA.startsWith("$runId-") && markerB.startsWith("$runId-")) { "消息标记必须不同且以本轮 runId 开头" }
        expectedOwnAccount = if (role == "a") accountA else accountB
        originalSession = session()
        if (role == "a") requireNotNull(originalSession) { "A 设备必须保留既有登录，禁止自动切换账号" }
        originalSession?.let { require(it.user.accountName.equals(expectedOwnAccount, ignoreCase = true)) { "当前登录不是本轮指定账号，停止且不退出" } }
        val preferences = DataStoreUserPreferenceStore(context)
        runBlocking {
            originalLanguage = preferences.appLanguage.first()
            preferences.setAppLanguage(AppLanguage.SimplifiedChinese)
        }
        compose.activityRule.scenario.recreate()
        compose.waitForIdle()
    }

    @After fun preserveSessionAndRestoreLanguage() {
        try {
            originalSession?.let { previous ->
                assertEquals("不得切换既有登录", previous.user.id, session()?.user?.id)
                assertEquals("不得切换既有设备会话", deviceId(previous), session()?.let(::deviceId))
            }
        } finally {
            originalLanguage?.let { language ->
                runBlocking { DataStoreUserPreferenceStore(context).setAppLanguage(language) }
            }
        }
    }

    @Test fun existingDemoAccountsExchangeMessagesAndReadReceipts() {
        val isA = argument("role") == "a"
        if (session() == null) {
            check(!isA)
            loginExistingAccount(requireNotNull(expectedOwnAccount), argument("fixturePassword"))
        }
        val signedIn = requireNotNull(session())
        assertTrue(signedIn.user.accountName.equals(expectedOwnAccount, ignoreCase = true))
        val api = APIClient(RedCodeEnvironment(apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL, wsUrl = BuildConfig.REDCODE_WS_URL))
        runBlocking { withTimeout(30_000) {
            val me = HttpAuthRemoteDataSource(api).me(signedIn.tokens.accessToken)
            assertEquals(signedIn.user.id, me.id)
            assertTrue(me.username.equals(expectedOwnAccount, ignoreCase = true))
        } }
        val friends = HttpFriendRemoteDataSource(api)
        val chat = HttpChatRemoteDataSource(api)
        val token = signedIn.tokens.accessToken
        val peerAccount = argument(if (isA) "accountB" else "accountA")
        val peer = runBlocking {
            withTimeout(30_000) {
                friends.fetchFriends(token).singleOrNull { it.user.username.equals(peerAccount, ignoreCase = true) }?.user
                    ?: error("指定 A/B 必须已有好友关系；用例不创建或修改好友关系")
            }
        }
        waitForTag("chat-list")
        openPrivateChat(peer.id)
        val roomId = awaitApi("私聊房间") {
            chat.fetchChats(token).firstOrNull { it.friendUserId == peer.id }?.roomId
        }
        val ownMarker = argument(if (isA) "markerA" else "markerB")
        val peerMarker = argument(if (isA) "markerB" else "markerA")
        val existing = runBlocking { withTimeout(30_000) { chat.loadMessages(roomId, token, limit = 50) } }
        check(existing.none { it.content == ownMarker }) { "本轮发送标记已存在，请使用新的 runId" }
        val reconnect = args.getString("reconnectMode") == "true"
        if (reconnect) {
            check(handshakeDirectory().mkdir()) { "握手目录已存在，请使用新的 runId" }
            signal("${argument("role")}-ready")
            // Host releases A only after verifying B is offline, then restores B after a-sent.
            awaitSignal(if (isA) "release-a" else "network-restored")
        }
        if (isA) {
            sendFromUi(ownMarker)
            if (reconnect) {
                awaitApi("离线期间发送消息落库") {
                    chat.loadMessages(roomId, token, limit = 50)
                        .singleOrNull { it.content == ownMarker && it.senderId == signedIn.user.id }?.id
                }
                signal("a-sent")
            }
            waitForMessage(peerMarker)
        } else {
            waitForMessage(peerMarker)
            sendFromUi(ownMarker)
        }
        val ownMessageId = awaitApi("本轮消息服务端 ID") {
            chat.loadMessages(roomId, token, limit = 50)
                .singleOrNull { it.content == ownMarker && it.senderId == signedIn.user.id }?.id
        }
        awaitApi("对端已读本轮消息") {
            true.takeIf { chat.fetchMessageReads(roomId, ownMessageId, token).any { it.userId == peer.id } }
        }
        awaitApi("本端未读清零") { true.takeIf { chat.fetchUnreadCount(roomId, token).unreadCount == 0 } }
        if (reconnect) {
            val received = runBlocking { withTimeout(30_000) { chat.loadMessages(roomId, token, limit = 50) } }
            assertEquals("本轮发送消息不得重复", 1, received.count { it.content == ownMarker && it.senderId == signedIn.user.id })
            assertEquals("本轮补收消息不得重复", 1, received.count { it.content == peerMarker && it.senderId == peer.id })
            for (message in received.filter { it.content == ownMarker || it.content == peerMarker }) {
                compose.onNodeWithTag("message-timeline").performScrollToNode(hasTestTag("message-actions-${message.id}"))
                assertEquals("本地列表消息 ID 不得重复", 1, compose.onAllNodesWithTag("message-actions-${message.id}").fetchSemanticsNodes().size)
            }
        }
        assertEquals(signedIn.user.id, session()?.user?.id)
        assertEquals(deviceId(signedIn), session()?.let(::deviceId))
        android.util.Log.i("DemoTwoDeviceChat", "PASS role=${argument("role")} runId=${argument("runId")} roomId=$roomId messageId=$ownMessageId peerRead=true unread=0")
        androidx.test.espresso.Espresso.closeSoftKeyboard()
        compose.onNodeWithTag("message-timeline").performScrollToNode(hasTestTag("message-actions-$ownMessageId"))
        compose.waitForIdle()
        captureUiAlignmentEvidence("live-demo-dual-${argument("role")}")
        // Retain only the newly sent markers as evidence; never delete or rewrite existing history.
    }

    private fun loginExistingAccount(account: String, password: String) {
        waitForTag("login-screen")
        compose.onNodeWithTag("account-input").performTextClearance()
        compose.onNodeWithTag("account-input").performTextInput(account)
        compose.onNodeWithTag("password-input").performTextClearance()
        compose.onNodeWithTag("password-input").performTextInput(password)
        androidx.test.espresso.Espresso.closeSoftKeyboard()
        val toggle = compose.onNodeWithTag("agreement-toggle")
        toggle.performScrollTo()
        if (runCatching { toggle.assertIsOn() }.isFailure) toggle.performClick()
        toggle.assertIsOn()
        compose.onNodeWithTag("auth-submit").performScrollTo().performClick()
        waitForTag("chat-list")
        assertTrue(session()?.user?.accountName.equals(account, ignoreCase = true))
    }

    private fun handshakeDirectory(): File = File(context.filesDir, "demo-dual-${argument("runId")}")

    private fun signal(name: String) {
        File(handshakeDirectory(), name).writeText(argument("runId"))
        android.util.Log.i("DemoTwoDeviceChat", "HANDSHAKE role=${argument("role")} runId=${argument("runId")} phase=$name")
    }

    private fun awaitSignal(name: String) = runBlocking {
        val file = File(handshakeDirectory(), name)
        try {
            withTimeout(180_000) {
                while (!file.exists() || file.readText().trim() != argument("runId")) delay(250)
            }
        } catch (error: Exception) {
            throw AssertionError("等待宿主网络握手 $name 失败", error)
        }
    }

    private fun openPrivateChat(peerId: String) {
        compose.onNodeWithText("联系人").performClick()
        waitForTag("contacts-screen")
        compose.waitUntil(60_000) {
            runCatching { compose.onNodeWithTag("contacts-list").performScrollToNode(hasTestTag("contact-row-$peerId")) }.isSuccess
        }
        compose.onNodeWithTag("contact-row-$peerId").performClick()
        waitForTag("contact-profile-screen")
        compose.onNodeWithTag("contact-profile-message").performClick()
        waitForTag("chat-detail")
    }

    private fun sendFromUi(marker: String) {
        assertEquals("保留已有草稿，不覆盖", "", compose.onNodeWithTag("message-input").fetchSemanticsNode().config[SemanticsProperties.EditableText].text)
        compose.onNodeWithTag("message-input").performClick().performTextInput(marker)
        compose.onNodeWithTag("send-message").performClick()
        compose.waitUntil(30_000) { compose.onNodeWithTag("message-input").fetchSemanticsNode().config[SemanticsProperties.EditableText].text.isEmpty() }
        waitForMessage(marker)
    }

    private fun waitForTag(tag: String) {
        compose.waitUntil(30_000) { runCatching { compose.onNodeWithTag(tag).assertIsDisplayed() }.isSuccess }
    }

    private fun deviceId(value: AuthSession): String {
        val bytes = android.util.Base64.decode(value.tokens.accessToken.split('.')[1], android.util.Base64.URL_SAFE or android.util.Base64.NO_WRAP)
        return org.json.JSONObject(String(bytes, Charsets.UTF_8)).getString("device_id")
    }

    private fun waitForMessage(marker: String) {
        compose.waitUntil(90_000) { runCatching { compose.onNodeWithText(marker, substring = false).assertIsDisplayed() }.isSuccess }
    }

    private fun <T : Any> awaitApi(label: String, read: suspend () -> T?): T = runBlocking {
        var result: T? = null
        try {
            withTimeout(90_000) {
                while (result == null) {
                    result = read()
                    if (result == null) {
                        compose.mainClock.advanceTimeBy(500)
                        delay(500)
                    }
                }
            }
        } catch (error: Exception) {
            throw AssertionError("等待 $label 失败", error)
        }
        requireNotNull(result)
    }
}
