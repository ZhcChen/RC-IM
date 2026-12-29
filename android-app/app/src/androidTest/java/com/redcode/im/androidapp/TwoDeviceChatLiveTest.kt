package com.redcode.im.androidapp

import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.assertTextContains
import androidx.compose.ui.test.hasTestTag
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.longClick
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performScrollTo
import androidx.compose.ui.test.performTextClearance
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.performTouchInput
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.chat.HttpChatRemoteDataSource
import com.redcode.im.androidapp.data.contacts.BackendFriendRequest
import com.redcode.im.androidapp.data.contacts.BackendUser
import com.redcode.im.androidapp.data.contacts.HttpFriendRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.flow.first
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.data.preferences.DataStoreUserPreferenceStore
import org.junit.Before
import org.junit.After
import kotlinx.coroutines.withTimeout
import org.junit.Rule
import org.junit.Test
import kotlin.time.Duration.Companion.seconds

/**
 * 双机 live 用例：由宿主脚本分别向两台真机传入 A/B 角色与同一批账号/标记，
 * 两台设备通过真实 API 建立好友关系后，分别从各自 UI 发送消息并等待对端消息。
 */
class TwoDeviceChatLiveTest {
    @get:Rule
    val composeRule = createAndroidComposeRule<MainActivity>()

    private var originalLanguage: AppLanguage? = null

    @Before
    fun useChineseFixtureLabels() {
        val store = DataStoreUserPreferenceStore(InstrumentationRegistry.getInstrumentation().targetContext)
        runBlocking {
            originalLanguage = store.appLanguage.first()
            store.setAppLanguage(AppLanguage.SimplifiedChinese)
        }
        composeRule.activityRule.scenario.recreate()
        composeRule.waitForIdle()
    }

    @After
    fun restoreFixtureLanguage() {
        val language = originalLanguage ?: return
        runBlocking {
            DataStoreUserPreferenceStore(InstrumentationRegistry.getInstrumentation().targetContext)
                .setAppLanguage(language)
        }
    }

    @Test
    fun physicalDevicesExchangePrivateMessages() {
        val args = InstrumentationRegistry.getArguments()
        val role = requireNotNull(args.getString("role")) { "缺少 role=a|b" }
        val accountA = requireNotNull(args.getString("accountA")) { "缺少 accountA" }
        val accountB = requireNotNull(args.getString("accountB")) { "缺少 accountB" }
        val nicknameA = requireNotNull(args.getString("nicknameA")) { "缺少 nicknameA" }
        val nicknameB = requireNotNull(args.getString("nicknameB")) { "缺少 nicknameB" }
        val markerA = requireNotNull(args.getString("markerA")) { "缺少 markerA" }
        val markerB = requireNotNull(args.getString("markerB")) { "缺少 markerB" }
        val password = args.getString("password") ?: "password1"
        require(role == "a" || role == "b") { "role 必须是 a 或 b，实际值: $role" }
        require(accountA.isNotBlank() && accountB.isNotBlank()) { "accountA/accountB 不能为空" }
        require(accountA != accountB) { "accountA/accountB 必须使用不同账号" }
        require(markerA.isNotBlank() && markerB.isNotBlank()) { "markerA/markerB 不能为空" }
        require(markerA != markerB) { "markerA/markerB 必须使用不同标记" }
        val isDeviceA = role == "a"
        val ownAccount = if (isDeviceA) accountA else accountB
        val peerAccount = if (isDeviceA) accountB else accountA
        val ownNickname = if (isDeviceA) nicknameA else nicknameB
        val ownMarker = if (isDeviceA) markerA else markerB
        val peerMarker = if (isDeviceA) markerB else markerA

        registerAndWaitForShell(ownAccount, ownNickname, password)

        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val apiClient =
            APIClient(
                RedCodeEnvironment(
                    apiBaseUrl = BuildConfig.REDCODE_API_BASE_URL,
                    wsUrl = BuildConfig.REDCODE_WS_URL,
                ),
            )
        val friendDataSource = HttpFriendRemoteDataSource(apiClient)
        val chatDataSource = HttpChatRemoteDataSource(apiClient)
        val session = SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(context)).session.value!!
        val peer = waitForUserByAccount(friendDataSource, peerAccount, session.tokens.accessToken)

        if (isDeviceA) {
            runBlocking {
                friendDataSource.sendFriendRequest(
                    targetUserId = peer.id,
                    message = "双机互聊验收",
                    token = session.tokens.accessToken,
                )
            }
        } else {
            runBlocking {
                val request = waitForIncomingRequest(friendDataSource, accountA, session.tokens.accessToken)
                friendDataSource.respondFriendRequest(
                    requestId = request.id,
                    accept = true,
                    token = session.tokens.accessToken,
                )
            }
        }
        waitUntilFriend(friendDataSource, peer.id, session.tokens.accessToken)

        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        openPrivateChat(peer.id)
        val roomId = findDirectRoomId(chatDataSource, peer.id, session.tokens.accessToken)
        sendMessage(ownMarker)

        if (isDeviceA) {
            waitForMessage(peerMarker, timeoutMillis = 90_000)
            waitForApiUnreadCount(
                chatDataSource = chatDataSource,
                roomId = roomId,
                expectedUnreadCount = 0,
                token = session.tokens.accessToken,
            )
        } else {
            waitForMessage(peerMarker, timeoutMillis = 90_000)
            waitForApiUnreadCount(
                chatDataSource = chatDataSource,
                roomId = roomId,
                expectedUnreadCount = 0,
                token = session.tokens.accessToken,
            )
            sendMessage(ownMarker)
            waitForMessage(ownMarker, timeoutMillis = 30_000)
        }

        val editedOwnMarker = "$ownMarker-edited"
        val editedPeerMarker = "$peerMarker-edited"
        if (isDeviceA) {
            val ownMessageId =
                waitForMessageId(
                    chatDataSource = chatDataSource,
                    roomId = roomId,
                    text = ownMarker,
                    token = session.tokens.accessToken,
                )
            editMessageFromUi(messageId = ownMessageId, newText = editedOwnMarker)
            waitForApiMessageEdited(
                chatDataSource = chatDataSource,
                roomId = roomId,
                messageId = ownMessageId,
                expectedText = editedOwnMarker,
                token = session.tokens.accessToken,
            )
            setMentionsOnlyFromUi(roomId)
            waitForApiNotificationMode(
                chatDataSource = chatDataSource,
                roomId = roomId,
                expectedMode = 1,
                token = session.tokens.accessToken,
            )
        } else {
            waitForMessage(editedPeerMarker, timeoutMillis = 90_000)
        }
    }

    private fun registerAndWaitForShell(account: String, nickname: String, password: String) {
        composeRule.onNodeWithTag("login-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("toggle-auth-mode").performClick()
        composeRule.onNodeWithTag("account-input").performTextInput(account)
        composeRule.onNodeWithTag("nickname-input").performTextInput(nickname)
        composeRule.onNodeWithTag("password-input").performTextInput(password)
        composeRule.onNodeWithTag("password-confirmation-input").performTextInput(password)
        ensureAgreementAccepted()
        composeRule.onNodeWithTag("auth-submit").performClick()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-list").assertIsDisplayed()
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

    private fun openPrivateChat(peerUserId: String) {
        composeRule.onNodeWithText("联系人").performClick()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            runCatching { composeRule.onNodeWithTag("contacts-screen").assertExists() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 60_000) {
            runCatching {
                composeRule
                    .onNodeWithTag("contacts-list")
                    .performScrollToNode(hasTestTag("contact-row-$peerUserId"))
            }.isSuccess
        }
        composeRule.onNodeWithTag("contact-row-$peerUserId").performClick()
        composeRule.onNodeWithTag("contact-profile-screen").assertIsDisplayed()
        composeRule.onNodeWithTag("contact-profile-message").performClick()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            runCatching { composeRule.onNodeWithTag("chat-detail").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-detail").assertIsDisplayed()
    }

    private fun sendMessage(text: String) {
        composeRule.onNodeWithTag("message-input").performClick()
        composeRule.onNodeWithTag("message-input").performTextInput(text)
        composeRule.waitUntil(timeoutMillis = 10_000) {
            runCatching { composeRule.onNodeWithTag("message-input").assertTextContains(text) }.isSuccess
        }
        composeRule.onNodeWithTag("send-message").performClick()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            runCatching { composeRule.onNodeWithTag("message-input").assertTextContains(text) }.isFailure
        }
        waitForMessage(text, timeoutMillis = 30_000)
    }

    private fun waitForMessage(text: String, timeoutMillis: Long) {
        try {
            composeRule.waitUntil(timeoutMillis = timeoutMillis) {
                composeRule
                    .onAllNodesWithText(text, substring = true)
                    .fetchSemanticsNodes()
                    .isNotEmpty()
            }
        } catch (error: Throwable) {
            val nodeCount =
                composeRule
                    .onAllNodesWithText(text, substring = true)
                    .fetchSemanticsNodes()
                    .size
            throw AssertionError("等待消息超时: $text, matchingNodes=$nodeCount", error)
        }
    }

    private fun findDirectRoomId(
        chatDataSource: HttpChatRemoteDataSource,
        peerUserId: String,
        token: String,
    ): String =
        runBlocking {
            var roomId: String? = null
            withTimeout(30.seconds) {
                while (roomId == null) {
                    roomId =
                        chatDataSource
                            .fetchChats(token)
                            .firstOrNull { it.friendUserId == peerUserId }
                            ?.roomId
                    if (roomId != null) break
                    delay(2_000)
                }
            }
            checkNotNull(roomId)
        }

    private fun waitForMessageId(
        chatDataSource: HttpChatRemoteDataSource,
        roomId: String,
        text: String,
        token: String,
    ): String =
        runBlocking {
            var messageId: String? = null
            withTimeout(30.seconds) {
                while (messageId == null) {
                    messageId =
                        chatDataSource
                            .loadMessages(roomId = roomId, token = token, limit = 50)
                            .firstOrNull { it.content == text }
                            ?.id
                    if (messageId != null) break
                    delay(1_000)
                }
            }
            checkNotNull(messageId)
        }

    private fun editMessageFromUi(messageId: String, newText: String) {
        composeRule
            .onNodeWithTag("message-timeline")
            .performScrollToNode(hasTestTag("message-actions-$messageId"))
        composeRule.onNodeWithTag("message-actions-$messageId").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("message-action-sheet").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("edit-message-$messageId").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("message-edit-input-$messageId").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("message-edit-input-$messageId").performClick()
        composeRule.onNodeWithTag("message-edit-input-$messageId").performTextClearance()
        composeRule.onNodeWithTag("message-edit-input-$messageId").performTextInput(newText)
        composeRule.onNodeWithTag("message-edit-save-$messageId").performClick()
        composeRule.waitUntil(timeoutMillis = 30_000) {
            composeRule
                .onAllNodesWithText(newText, substring = true)
                .fetchSemanticsNodes()
                .isNotEmpty()
        }
    }

    private fun waitForApiMessageEdited(
        chatDataSource: HttpChatRemoteDataSource,
        roomId: String,
        messageId: String,
        expectedText: String,
        token: String,
    ) {
        runBlocking {
            withTimeout(30.seconds) {
                while (true) {
                    val updated =
                        chatDataSource
                            .loadMessages(roomId = roomId, token = token, limit = 50)
                            .firstOrNull { it.id == messageId }
                    if (updated?.isEdited == true && updated.content == expectedText) {
                        return@withTimeout
                    }
                    delay(1_000)
                }
            }
        }
    }

    private fun setMentionsOnlyFromUi(roomId: String) {
        composeRule.activityRule.scenario.recreate()
        composeRule.waitUntil(timeoutMillis = 10_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("chat-row-$roomId").performTouchInput { longClick() }
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("notification-mode-mentions").assertExists() }.isSuccess
        }
        composeRule.onNodeWithTag("notification-mode-mentions").performClick()
    }

    private fun waitForApiNotificationMode(
        chatDataSource: HttpChatRemoteDataSource,
        roomId: String,
        expectedMode: Int,
        token: String,
    ) {
        runBlocking {
            withTimeout(30.seconds) {
                while (true) {
                    val chat =
                        chatDataSource
                            .fetchChats(token)
                            .firstOrNull { it.roomId == roomId }
                    if (chat?.notificationSettings == expectedMode) {
                        return@withTimeout
                    }
                    delay(1_000)
                }
            }
        }
    }

    private fun waitForApiUnreadCount(
        chatDataSource: HttpChatRemoteDataSource,
        roomId: String,
        expectedUnreadCount: Int,
        token: String,
    ) {
        runBlocking {
            withTimeout(30.seconds) {
                while (true) {
                    if (chatDataSource.fetchUnreadCount(roomId, token).unreadCount == expectedUnreadCount) {
                        return@withTimeout
                    }
                    delay(1_000)
                }
            }
        }
    }

    private fun waitForUserByAccount(
        friendDataSource: HttpFriendRemoteDataSource,
        account: String,
        token: String,
    ): BackendUser =
        runBlocking {
            var found: BackendUser? = null
            withTimeout(90.seconds) {
                while (found == null) {
                    found =
                        friendDataSource
                            .searchUsers(account, token)
                            .firstOrNull { it.username == account }
                    if (found != null) break
                    delay(2_000)
                }
            }
            checkNotNull(found)
        }

    private fun waitForIncomingRequest(
        friendDataSource: HttpFriendRemoteDataSource,
        requesterAccount: String,
        token: String,
    ): BackendFriendRequest =
        runBlocking {
            var request: BackendFriendRequest? = null
            withTimeout(90.seconds) {
                while (request == null) {
                    request =
                        friendDataSource
                            .fetchFriendRequests(
                                direction = "incoming",
                                status = "pending",
                                token = token,
                            ).firstOrNull { it.requester.username == requesterAccount }
                    if (request != null) break
                    delay(2_000)
                }
            }
            checkNotNull(request)
        }

    private fun waitUntilFriend(
        friendDataSource: HttpFriendRemoteDataSource,
        peerUserId: String,
        token: String,
    ) {
        runBlocking {
            withTimeout(60.seconds) {
                while (true) {
                    if (friendDataSource.fetchFriends(token).any { it.user.id == peerUserId }) {
                        return@withTimeout
                    }
                    delay(2_000)
                }
            }
        }
    }
}
