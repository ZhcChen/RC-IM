package com.redcode.im.androidapp

import android.content.ComponentName
import android.content.Intent
import android.net.Uri
import android.os.SystemClock
import androidx.core.app.NotificationManagerCompat
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.notifications.AndroidNotificationDispatcher
import com.redcode.im.androidapp.feature.notifications.ConversationNotificationHistory
import com.redcode.im.androidapp.feature.notifications.MessageNotificationIds
import com.redcode.im.androidapp.feature.notifications.NotificationMessage
import com.redcode.im.androidapp.feature.notifications.NotificationReplyBridge
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

/**
 * 2026-12-01 Android 独立审查修复的设备验证（L2）：真实 Activity 生命周期、真实 NotificationManager、真实 Application。
 * 不登录账号、不访问后端；在未登录的独立测试包上运行。
 */
@RunWith(AndroidJUnit4::class)
class AndroidReviewFixesInstrumentedTest {
    private val context = InstrumentationRegistry.getInstrumentation().targetContext

    private fun shareIntent(vararg streams: Uri, text: String? = "review-share-text"): Intent =
        Intent(if (streams.size > 1) Intent.ACTION_SEND_MULTIPLE else Intent.ACTION_SEND).apply {
            component = ComponentName(context, MainActivity::class.java)
            type = "*/*"
            text?.let { putExtra(Intent.EXTRA_TEXT, it) }
            if (streams.size > 1) {
                putParcelableArrayListExtra(Intent.EXTRA_STREAM, ArrayList(streams.toList()))
            } else if (streams.size == 1) {
                putExtra(Intent.EXTRA_STREAM, streams[0])
            }
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }

    /** 审查 #1：file:// 与本应用 FileProvider 的 Uri 不进入分享内容，文字照常保留。 */
    @Test
    fun shareRejectsPrivateFileAndOwnProviderUris() {
        val pkg = context.packageName
        val privateFile = Uri.parse("file:///data/data/$pkg/shared_prefs/secret.xml")
        val ownProvider = Uri.parse("content://$pkg.fileprovider/redcode_diagnostic_logs/Chatly-logs.zip")
        val userPrefixed = Uri.parse("content://0@$pkg.fileprovider/redcode_media/a.jpg")
        val activity = launch(shareIntent(privateFile, ownProvider, userPrefixed))
        try {
            val share = onMain { activity.pendingShareForTest }
            assertNotNull("文字分享应保留", share)
            assertEquals("review-share-text", share?.text)
            assertEquals("私有文件 / 本应用 provider 的 Uri 必须被拒绝", emptyList<Uri>(), share?.uris)
        } finally {
            finish(activity)
        }
    }

    /** 审查 #7：重建不重复解析启动 Intent；未选完会话的分享从 saved state 恢复，取消后重建也不再出现。 */
    @Test
    fun recreateRestoresPendingShareOnceAndDoesNotReparseIntent() {
        var activity = launch(shareIntent())
        try {
            assertEquals("review-share-text", onMain { activity.pendingShareForTest?.text })
            activity = recreate(activity)
            assertEquals("选择会话途中重建，分享不能丢失", "review-share-text", onMain { activity.pendingShareForTest?.text })
            onMain { activity.cancelPendingShareForTest() }
            activity = recreate(activity)
            assertNull("取消后重建不能再次弹出分享", onMain { activity.pendingShareForTest })
            assertEquals("已处理的 Intent 应标记消费", Intent.ACTION_MAIN, onMain { activity.intent.action })
        } finally {
            finish(activity)
        }
    }

    /** 审查 #4：发送通道挂在进程上——不启动任何 Activity 也已登记（未登录时返回失败而不是“无通道”）。 */
    @Test
    fun quickReplySenderRegisteredWithoutActivity() {
        val result = runBlocking { NotificationReplyBridge.send("review-room-without-ui", "hola") }
        assertEquals("进程级通道应存在；未登录返回 false", false, result)
    }

    /**
     * 审查 #3 / #4：不启动界面，直接投递通知“回复”广播（RemoteInput 结果）——接收器经进程级通道发送并更新通知；
     * 未登录时发送失败，通知显示失败提示（而不是“打开应用重试”的无通道状态或一直转圈）。
     */
    @Test
    fun quickReplyBroadcastUpdatesNotificationWithoutUi() {
        val manager = NotificationManagerCompat.from(context)
        assertTrue("需要先授予通知权限", manager.areNotificationsEnabled())
        AndroidNotificationDispatcher(context).ensureChannels()
        val room = "review-reply-${System.nanoTime()}"
        val id = MessageNotificationIds.forRoom(room)
        val intent = com.redcode.im.androidapp.feature.notifications.NotificationReplyReceiver.intent(context, room, "direct", "Review")
        val results = android.os.Bundle().apply {
            putCharSequence(com.redcode.im.androidapp.feature.notifications.NotificationReplyReceiver.KEY_REPLY_TEXT, "hola")
        }
        androidx.core.app.RemoteInput.addResultsToIntent(
            arrayOf(androidx.core.app.RemoteInput.Builder(com.redcode.im.androidapp.feature.notifications.NotificationReplyReceiver.KEY_REPLY_TEXT).build()),
            intent,
            results,
        )
        val failedText = com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_t050_notification_reply_failed)
        try {
            context.sendBroadcast(intent)
            await {
                manager.activeNotifications.any {
                    it.id == id && it.notification.extras.getCharSequence(android.app.Notification.EXTRA_TEXT)?.toString() == failedText
                }
            }
        } finally {
            manager.cancel(id)
            manager.cancel(MessageNotificationIds.SUMMARY_ID)
        }
    }

    /** 审查 #5：进程重启后（内存历史为空）撤销一个会话，不能连带撤掉其它会话的通知。 */
    @Test
    fun cancelRoomKeepsOtherConversationsAfterProcessRestart() {
        val manager = NotificationManagerCompat.from(context)
        assertTrue("需要先授予通知权限", manager.areNotificationsEnabled())
        val roomA = "review-a-${System.nanoTime()}"
        val roomB = "review-b-${System.nanoTime()}"
        val idA = MessageNotificationIds.forRoom(roomA)
        val idB = MessageNotificationIds.forRoom(roomB)
        val before = AndroidNotificationDispatcher(context, history = ConversationNotificationHistory())
        before.ensureChannels()
        try {
            listOf(roomA, roomB).forEachIndexed { index, room ->
                before.showMessageNotification(
                    NotificationMessage(
                        roomId = room,
                        roomType = "direct",
                        chatName = "Review $index",
                        senderName = "Ana",
                        text = "m$index",
                        messageId = "review-msg-$room",
                    ),
                )
            }
            await { manager.activeNotifications.map { it.id }.containsAll(listOf(idA, idB, MessageNotificationIds.SUMMARY_ID)) }
            // 模拟进程重启：新的派发器、空的内存历史。
            val after = AndroidNotificationDispatcher(context, history = ConversationNotificationHistory())
            after.cancelRoom(roomA)
            await { manager.activeNotifications.none { it.id == idA } }
            SystemClock.sleep(500)
            val ids = manager.activeNotifications.map { it.id }
            assertTrue("会话 B 的通知不能被连带撤销：$ids", idB in ids)
            assertTrue("还有子通知时摘要应保留：$ids", MessageNotificationIds.SUMMARY_ID in ids)
            after.cancelRoom(roomB)
            await { manager.activeNotifications.none { it.id == idB || it.id == MessageNotificationIds.SUMMARY_ID } }
        } finally {
            manager.cancel(idA)
            manager.cancel(idB)
            manager.cancel(MessageNotificationIds.SUMMARY_ID)
        }
    }

    private val instrumentation = InstrumentationRegistry.getInstrumentation()

    private fun <T> onMain(block: () -> T): T {
        var result: Result<T>? = null
        instrumentation.runOnMainSync { result = runCatching(block) }
        return result!!.getOrThrow()
    }

    /** MainActivity 处理后会把 getIntent() 换成 MAIN（标记消费），ActivityScenario 按 Intent 匹配跟踪不到，这里按阶段查找。 */
    private fun resumedMain(except: MainActivity? = null): MainActivity? =
        onMain {
            androidx.test.runner.lifecycle.ActivityLifecycleMonitorRegistry.getInstance()
                .getActivitiesInStage(androidx.test.runner.lifecycle.Stage.RESUMED)
                .filterIsInstance<MainActivity>()
                .firstOrNull { it !== except }
        }

    private fun awaitResumed(except: MainActivity? = null): MainActivity {
        val deadline = SystemClock.elapsedRealtime() + 15_000
        while (SystemClock.elapsedRealtime() < deadline) {
            resumedMain(except)?.let { return it }
            SystemClock.sleep(100)
        }
        throw AssertionError("MainActivity 未在 15 秒内进入 RESUMED")
    }

    private fun launch(intent: Intent): MainActivity {
        context.startActivity(intent)
        return awaitResumed()
    }

    private fun recreate(activity: MainActivity): MainActivity {
        onMain { activity.recreate() }
        return awaitResumed(except = activity)
    }

    private fun finish(activity: MainActivity) {
        onMain { activity.finish() }
        SystemClock.sleep(500)
    }

    private fun await(condition: () -> Boolean) {
        val deadline = SystemClock.elapsedRealtime() + 5_000
        while (!condition() && SystemClock.elapsedRealtime() < deadline) SystemClock.sleep(50)
        assertTrue("状态未在 5 秒内收敛", condition())
    }
}
