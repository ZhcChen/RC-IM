package com.redcode.im.androidapp

import android.os.SystemClock
import androidx.core.app.NotificationManagerCompat
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.notifications.AndroidNotificationDispatcher
import com.redcode.im.androidapp.feature.notifications.NotificationMessage
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class AndroidNotificationDispatcherInstrumentedTest {
    @Test
    fun localMessageNotificationBecomesActiveSystemNotification() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val manager = NotificationManagerCompat.from(context)
        assertTrue(
            "Android 13+ 需要先授予通知权限再运行本用例",
            manager.areNotificationsEnabled(),
        )
        val dispatcher = AndroidNotificationDispatcher(context)
        dispatcher.ensureChannels()
        val message =
            NotificationMessage(
                roomId = "notification-live-${java.util.UUID.randomUUID()}",
                roomType = "group",
                chatName = "本地通知验收",
                senderName = "Alice",
                text = "A5 本地通知真机验证",
                messageId = "message-live-1",
            )

        val notificationId = message.roomId.hashCode()
        try {
            assertTrue(manager.activeNotifications.none { it.id == notificationId })
            dispatcher.showMessageNotification(message)
            awaitNotification { manager.activeNotifications.any { it.id == notificationId } }
            val active = manager.activeNotifications.firstOrNull { it.id == notificationId }
            assertNotNull("未找到系统活跃通知", active)
            val extras = active?.notification?.extras
            // T050 起群会话用 MessagingStyle（群会话）：会话名放在 EXTRA_CONVERSATION_TITLE；
            // EXTRA_TITLE 由系统按“会话名 + 分隔符 + 最近发送者”拼接（分隔符随系统语言），只断言以会话名开头且带发送者。
            assertEquals(
                "本地通知验收",
                extras?.getCharSequence(android.app.Notification.EXTRA_CONVERSATION_TITLE)?.toString(),
            )
            val title = extras?.getCharSequence(android.app.Notification.EXTRA_TITLE)?.toString().orEmpty()
            assertTrue("标题应以会话名开头：$title", title.startsWith("本地通知验收"))
            assertTrue("群会话标题应带发送者：$title", title.contains("Alice"))
        } finally {
            manager.cancel(notificationId)
            awaitNotification { manager.activeNotifications.none { it.id == notificationId } }
        }
    }

    private fun awaitNotification(condition: () -> Boolean) {
        val deadline = SystemClock.elapsedRealtime() + 5_000
        while (!condition() && SystemClock.elapsedRealtime() < deadline) {
            SystemClock.sleep(50)
        }
        assertTrue("系统通知状态未在 5 秒内收敛", condition())
    }
}
