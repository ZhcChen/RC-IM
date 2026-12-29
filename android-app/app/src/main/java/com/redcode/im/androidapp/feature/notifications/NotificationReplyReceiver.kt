package com.redcode.im.androidapp.feature.notifications

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import androidx.core.app.RemoteInput
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.logId
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.async
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/**
 * 011 T050 通知快捷回复的发送通道：由进程级的 [com.redcode.im.androidapp.RedCodeApplication] 在启动时登记
 * （不依赖界面是否存活；需要时按需建立进程级 AppContainer），回复走与会话内相同的发送接口（含 E2EE 路由、
 * 本地消息落库、按本地消息 id 派生的幂等键）。
 */
object NotificationReplyBridge {
    fun interface Sender {
        /** 发送成功返回 true；取消必须原样抛出 [CancellationException]。 */
        suspend fun send(roomId: String, text: String): Boolean
    }

    @Volatile private var sender: Sender? = null

    fun register(sender: Sender) {
        this.sender = sender
    }

    fun unregister(sender: Sender) {
        if (this.sender === sender) this.sender = null
    }

    /** 返回 null 表示当前没有可用的发送通道；取消不吞掉。 */
    suspend fun send(roomId: String, text: String): Boolean? {
        val current = sender ?: return null
        return try {
            current.send(roomId, text)
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            AppLog.w("notify", "quick reply sender failed", error)
            false
        }
    }
}

/** 快捷回复在通知上的状态。 */
enum class NotificationReplyState { Sent, Failed, Unavailable, Sending }

/**
 * 快捷回复的执行：发送放在进程级作用域里，不随广播接收器的时间窗取消（取消会让已到达服务端的请求在本地
 * 停在“发送中 / 失败”，用户重试就重复）。[awaitMillis] 内拿到结果直接返回；否则先返回 [NotificationReplyState.Sending]，
 * 结果回来后经 [onLateResult] 更新通知。
 */
class NotificationReplyRunner(
    private val scope: CoroutineScope,
    private val awaitMillis: Long,
    private val send: suspend (roomId: String, text: String) -> Boolean?,
) {
    suspend fun run(
        roomId: String,
        text: String,
        onLateResult: (NotificationReplyState) -> Unit,
    ): NotificationReplyState {
        val job = scope.async { stateOf(send(roomId, text)) }
        val early = withTimeoutOrNull(awaitMillis) { job.await() }
        if (early != null) return early
        scope.launch {
            val state =
                try {
                    job.await()
                } catch (error: CancellationException) {
                    NotificationReplyState.Failed
                }
            onLateResult(state)
        }
        return NotificationReplyState.Sending
    }

    private fun stateOf(result: Boolean?): NotificationReplyState =
        when (result) {
            null -> NotificationReplyState.Unavailable
            true -> NotificationReplyState.Sent
            false -> NotificationReplyState.Failed
        }

    companion object {
        /** 进程级作用域：发送不随接收器结束而取消。 */
        val processScope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    }
}

/** 快捷回复的纯逻辑：裁剪空白，空回复不发送。 */
object NotificationReplyText {
    fun normalize(raw: CharSequence?): String? = raw?.toString()?.trim()?.takeIf { it.isNotEmpty() }
}

class NotificationReplyReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val roomId = intent.getStringExtra(EXTRA_ROOM_ID)?.takeIf { it.isNotBlank() } ?: return
        if (intent.action == ACTION_DISMISS) {
            // 用户划掉会话通知（deleteIntent）：清理该会话的通知历史。
            AndroidNotificationDispatcher(context.applicationContext).onConversationDismissed(roomId)
            return
        }
        val roomType = intent.getStringExtra(EXTRA_ROOM_TYPE).orEmpty()
        val chatName = intent.getStringExtra(EXTRA_CHAT_NAME).orEmpty()
        val text = NotificationReplyText.normalize(RemoteInput.getResultsFromIntent(intent)?.getCharSequence(KEY_REPLY_TEXT))
        val dispatcher = AndroidNotificationDispatcher(context.applicationContext)
        if (text == null) {
            dispatcher.showReplyResult(roomId, roomType, chatName, replyText = null, state = NotificationReplyState.Sent)
            return
        }
        val pending = goAsync()
        dispatcher.showReplyResult(roomId, roomType, chatName, replyText = text, state = NotificationReplyState.Sending)
        NotificationReplyRunner.processScope.launch {
            try {
                // 广播接收器的异步窗口约 10 秒：窗口内等结果，超时只停止等待，不取消发送。
                val state =
                    runner.run(roomId, text) { late ->
                        AppLog.i("notify", "quick reply room=${logId(roomId)} late result=$late")
                        dispatcher.showReplyResult(roomId, roomType, chatName, replyText = text, state = late)
                    }
                AppLog.i("notify", "quick reply room=${logId(roomId)} result=$state")
                if (state != NotificationReplyState.Sending) {
                    dispatcher.showReplyResult(roomId, roomType, chatName, replyText = text, state = state)
                }
            } finally {
                pending.finish()
            }
        }
    }

    companion object {
        const val KEY_REPLY_TEXT = "redcode.notification.reply_text"
        private const val ACTION_REPLY = "com.redcode.im.androidapp.action.NOTIFICATION_REPLY"
        private const val ACTION_DISMISS = "com.redcode.im.androidapp.action.NOTIFICATION_DISMISS"
        private const val EXTRA_ROOM_ID = "redcode.reply.room_id"
        private const val EXTRA_ROOM_TYPE = "redcode.reply.room_type"
        private const val EXTRA_CHAT_NAME = "redcode.reply.chat_name"
        private const val SEND_TIMEOUT_MS = 8_000L

        private val runner =
            NotificationReplyRunner(NotificationReplyRunner.processScope, SEND_TIMEOUT_MS) { roomId, text ->
                NotificationReplyBridge.send(roomId, text)
            }

        fun intent(
            context: Context,
            roomId: String,
            roomType: String,
            chatName: String,
        ): Intent =
            Intent(context, NotificationReplyReceiver::class.java).apply {
                action = ACTION_REPLY
                // 显式组件 + 每个会话不同的 data，避免 PendingIntent 被不同会话复用。
                data = android.net.Uri.parse("redcode-reply://room/$roomId")
                putExtra(EXTRA_ROOM_ID, roomId)
                putExtra(EXTRA_ROOM_TYPE, roomType)
                putExtra(EXTRA_CHAT_NAME, chatName)
            }

        /** 会话通知被划掉时的 deleteIntent（显式组件 + 每会话不同 data）。 */
        fun dismissIntent(
            context: Context,
            roomId: String,
        ): Intent =
            Intent(context, NotificationReplyReceiver::class.java).apply {
                action = ACTION_DISMISS
                data = android.net.Uri.parse("redcode-dismiss://room/$roomId")
                putExtra(EXTRA_ROOM_ID, roomId)
            }
    }
}
