package com.redcode.im.androidapp

import androidx.activity.ComponentActivity
import androidx.compose.ui.test.junit4.createAndroidComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.lifecycle.Lifecycle
import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.di.AppContainer
import com.redcode.im.androidapp.feature.notifications.InMemoryNotificationDispatcher
import com.redcode.im.androidapp.realtime.RedCodeWebSocket
import com.redcode.im.androidapp.realtime.RedCodeWebSocketClient
import com.redcode.im.androidapp.realtime.RedCodeWebSocketListener
import com.redcode.im.androidapp.realtime.WebSocketConnector
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class BackgroundNotificationUiTest {
    @get:Rule
    val composeRule = createAndroidComposeRule<ComponentActivity>()

    @Test
    fun appProcessMessagesCreateNotificationsOutsideTheActiveChat() {
        val authRepository = InMemoryAuthRepository()
        runBlocking { authRepository.register("tester", "password1") }
        val connector = FakeWebSocketConnector()
        val client = RedCodeWebSocketClient(RedCodeEnvironment.localEmulator(), connector = connector)
        val dispatcher = InMemoryNotificationDispatcher()
        val container =
            AppContainer(
                environment = RedCodeEnvironment.localEmulator(),
                authRepositoryOverride = authRepository,
                chatRepositoryOverride = InMemoryChatRepository(),
                contactsRepositoryOverride = InMemoryContactsRepository(),
                roomRepositoryOverride = InMemoryRoomRepository(),
                webSocketClientOverride = client,
                notificationDispatcherOverride = dispatcher,
            )

        composeRule.setContent {
            RedCodeTheme {
                RedCodeApp(container = container)
            }
        }
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("chat-list").assertExists() }.isSuccess
        }
        composeRule.waitUntil(timeoutMillis = 5_000) { connector.socket != null }
        connector.open()
        connector.message("""{"type":"authed","user_id":"user-1","conn_id":"conn-1"}""")

        composeRule.activityRule.scenario.moveToState(Lifecycle.State.STARTED)
        composeRule.waitForIdle()
        Thread.sleep(300)
        connector.message(
            """{"type":"message","room_id":"room-bg","room_type":"private","chat_name":"后台消息","sender_name":"Alice","content":"你好"}""",
        )
        composeRule.waitUntil(timeoutMillis = 5_000) { dispatcher.shown.isNotEmpty() }

        assertEquals(1, dispatcher.shown.size)
        assertEquals("后台消息", dispatcher.shown.first().chatName)
        assertEquals("你好", dispatcher.shown.first().text)

        composeRule.activityRule.scenario.moveToState(Lifecycle.State.RESUMED)
        composeRule.waitForIdle()
        Thread.sleep(300)
        connector.message(
            """{"type":"message","room_id":"room-fg","room_type":"private","chat_name":"前台消息","sender_id":"user-b","sender_name":"Bob","content":"前台也应通知"}""",
        )
        composeRule.waitUntil(timeoutMillis = 5_000) { dispatcher.shown.size == 2 }

        assertEquals("前台消息", dispatcher.shown.last().chatName)
        assertEquals("前台也应通知", dispatcher.shown.last().text)
    }
}

private class FakeWebSocketConnector : WebSocketConnector {
    private val listeners = mutableListOf<RedCodeWebSocketListener>()
    private val sockets = mutableListOf<FakeWebSocket>()

    val socket: FakeWebSocket?
        get() = sockets.lastOrNull()

    override fun connect(
        url: String,
        listener: RedCodeWebSocketListener,
    ): RedCodeWebSocket {
        val socket = FakeWebSocket()
        listeners += listener
        sockets += socket
        return socket
    }

    fun open() {
        listeners.last().onOpen(sockets.last())
    }

    fun message(text: String) {
        listeners.last().onMessage(text)
    }
}

private class FakeWebSocket : RedCodeWebSocket {
    override fun send(text: String): Boolean = true

    override fun close(
        code: Int,
        reason: String?,
    ): Boolean = true

    override fun cancel() = Unit
}
