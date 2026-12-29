package com.redcode.im.androidapp.feature.notifications

import android.util.Log
import com.google.firebase.messaging.FirebaseMessagingService
import com.google.firebase.messaging.RemoteMessage
import com.redcode.im.androidapp.RedCodeApplication
import com.redcode.im.androidapp.data.auth.AndroidKeystoreKeyValueStore
import com.redcode.im.androidapp.data.auth.SerializedAuthSessionStore
import com.redcode.im.androidapp.data.push.PushSession
import com.redcode.im.androidapp.core.logging.AppLog
import com.redcode.im.androidapp.core.logging.logId
import kotlinx.coroutines.runBlocking

/**
 * FCM 入口。仅在应用带有 google-services 配置时才会被系统调用；
 * 后台/被杀时系统自己显示 notification 负载，这里只处理 onNewToken 与前台到达的消息。
 */
class RedCodeFirebaseMessagingService : FirebaseMessagingService() {
    override fun attachBaseContext(base: android.content.Context) {
        super.attachBaseContext(com.redcode.im.androidapp.core.config.AppLocaleContext.wrap(base))
    }

    override fun onNewToken(token: String) {
        val runtime = (application as RedCodeApplication).pushRuntime
        // onNewToken 在短生命周期的 Service 线程回调，阻塞等待登记完成，避免进程在请求中途被回收。
        AppLog.i("push", "fcm new token received")
        runCatching {
            runBlocking {
                kotlinx.coroutines.withTimeoutOrNull(15_000L) {
                    runtime.registrar.onNewToken(token, loadSession())
                }
            }
        }.onSuccess { AppLog.i("push", "fcm new token handled result=$it") }
            .onFailure {
                Log.w(TAG, "处理新的 FCM 令牌失败：${it.javaClass.simpleName}")
                AppLog.w("push", "fcm new token handling failed", it)
            }
    }

    override fun onMessageReceived(message: RemoteMessage) {
        val runtime = (application as RedCodeApplication).pushRuntime
        val payload =
            PushPayload.parse(
                data = message.data,
                notificationTitle = message.notification?.title,
                notificationBody = message.notification?.body,
            )
        val presence = AppPresence.snapshot()
        val context = "source=fcm foreground=${presence.appInForeground} open_room=${logId(presence.activeRoomId)}"
        AppLog.i(
            "push",
            "fcm message type=${payload.type} room=${logId(payload.roomId)} msg=${logId(payload.messageId ?: payload.requestId)} " +
                "sender=${logId(payload.senderId)} priority=${message.priority} has_notification=${message.notification != null}",
        )
        // 仅在本机已为某账号登记推送时才渲染；退出登录后（登记已清除）收到的残余消息直接丢弃。
        val registeredUserId =
            runtime.store.registration()?.userId ?: run {
                NotificationDecisionLog.skip(NotificationSkipReason.NoRegisteredAccount, payload.roomId, payload.messageId, payload.type, context)
                return
            }
        val decision =
            PushMessagePolicy.decide(
                payload = payload,
                presence = presence,
                notificationsEnabled = runtime.store.notificationsEnabled,
                currentUserId = registeredUserId,
            )
        when (decision) {
            is PushRenderDecision.Show ->
                runCatching { runtime.dispatcher.showMessageNotification(decision.message.copy(diagnostics = context)) }
                    .onFailure {
                        Log.w(TAG, "渲染推送通知失败：${it.javaClass.simpleName}")
                        AppLog.w("notify", "show failed room=${logId(payload.roomId)} msg=${logId(payload.messageId)} $context", it)
                    }
            is PushRenderDecision.Skip -> {
                Log.d(TAG, "跳过推送通知：${decision.reason}")
                NotificationDecisionLog.skip(decision.reason.logReason(), payload.roomId, payload.messageId, payload.type, context)
            }
        }
    }

    private fun loadSession(): PushSession? {
        val session =
            SerializedAuthSessionStore(AndroidKeystoreKeyValueStore(applicationContext)).session.value
                ?: return null
        return PushSession(session.user.id, session.tokens.accessToken)
    }

    private companion object {
        const val TAG = "RedCodePush"
    }
}
