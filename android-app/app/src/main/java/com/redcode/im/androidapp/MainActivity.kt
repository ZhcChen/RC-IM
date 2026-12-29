package com.redcode.im.androidapp

import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.core.view.WindowCompat
import androidx.lifecycle.lifecycleScope
import androidx.compose.material3.Button
import androidx.compose.material3.Text
import androidx.compose.foundation.layout.Column
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.feature.notifications.NotificationDestination
import com.redcode.im.androidapp.feature.notifications.NotificationIntents
import com.redcode.im.androidapp.ui.theme.RedCodeTheme

class MainActivity : ComponentActivity() {
    override fun attachBaseContext(newBase: android.content.Context) {
        super.attachBaseContext(com.redcode.im.androidapp.core.config.AppLocaleContext.wrap(newBase))
    }

    private var pendingNotificationChat by mutableStateOf<ChatSummary?>(null)
    private var pendingNotificationDestination by mutableStateOf<NotificationDestination?>(null)

    /** 系统级唤起的群邀请码（`https://www.imchatly.com/g/<code>` / `a.imchatly.com`，011 FR-027）。 */
    private var pendingGroupInviteCode by mutableStateOf<String?>(null)

    /** 011 T050：系统“分享到 Chatly”（ACTION_SEND / ACTION_SEND_MULTIPLE）带来的内容，选完会话后清空。 */
    private var pendingShare by mutableStateOf<com.redcode.im.androidapp.feature.share.SharePayload?>(null)

    private fun parseGroupInvite(intent: android.content.Intent?): String? =
        intent
            ?.takeIf { it.action == android.content.Intent.ACTION_VIEW }
            ?.dataString
            ?.let(com.redcode.im.androidapp.feature.rooms.v4.V4InviteLinkCode::codeFromUrl)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        requestHighestRefreshRate()
        WindowCompat.getInsetsController(window, window.decorView).apply {
            isAppearanceLightStatusBars = true
            isAppearanceLightNavigationBars = true
        }
        // 审查 #7：启动 Intent 只在首次创建时解析。配置变化重建、进程被回收后从最近任务恢复（带 savedInstanceState），
        // 或从最近任务重新启动（系统重投原始 Intent，带 FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY）都不再处理，
        // 避免分享确认框 / 通知跳转重复出现；尚未选完会话的分享从 saved state 恢复，不静默丢失。
        if (LaunchIntentPolicy.shouldHandleLaunchIntent(savedInstanceState != null, intent?.flags ?: 0)) {
            handleIncomingIntent(intent)
        } else {
            pendingShare = savedInstanceState?.let(ShareSavedState::restore)
        }
        markIntentConsumed()
        val graph = (application as RedCodeApplication).processGraph
        val localChatRepository = graph.localChatRepository
        val container = graph.container
        fun startAfterRecovery() {
            lifecycleScope.launch {
                try {
                    (application as RedCodeApplication).startupRecovery.awaitRecovery {
                        localChatRepository.recoverInterruptedMessages()
                    }
                } catch (error: CancellationException) {
                    throw error
                } catch (error: Exception) {
                    setContent {
                        RedCodeTheme {
                            Column {
                                Text(getString(R.string.message_recovery_failed))
                                Button(onClick = { startAfterRecovery() }) {
                                    Text(getString(R.string.message_recovery_retry))
                                }
                            }
                        }
                    }
                    return@launch
                }
                setContent {
                    RedCodeTheme {
                        RedCodeApp(
                            container = container,
                            notificationChat = pendingNotificationChat,
                            onNotificationChatConsumed = { pendingNotificationChat = null },
                            notificationDestination = pendingNotificationDestination,
                            onNotificationDestinationConsumed = { pendingNotificationDestination = null },
                            pendingGroupInviteCode = pendingGroupInviteCode,
                            onPendingGroupInviteConsumed = { pendingGroupInviteCode = null },
                            pendingShare = pendingShare,
                            onShareCancelled = { pendingShare = null },
                            onShareTargetChosen = { chat ->
                                pendingShare?.let { com.redcode.im.androidapp.feature.share.PendingShareStore.put(chat.roomId, it) }
                                pendingShare = null
                                pendingNotificationChat = chat
                            },
                        )
                    }
                }
            }
        }
        startAfterRecovery()
    }

    /** 主动请求设备最高显示模式，避免 Android 12+ 默认以 60Hz 兼容模式渲染。 */
    @Suppress("DEPRECATION")
    private fun requestHighestRefreshRate() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return
        val highestMode =
            windowManager.defaultDisplay.supportedModes.maxByOrNull { it.refreshRate } ?: return
        val attributes = window.attributes
        if (attributes.preferredDisplayModeId == highestMode.modeId) return
        attributes.preferredDisplayModeId = highestMode.modeId
        window.attributes = attributes
    }

    override fun onNewIntent(intent: android.content.Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
        markIntentConsumed()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        pendingShare?.let { ShareSavedState.save(outState, it) }
    }

    private fun handleIncomingIntent(intent: android.content.Intent?) {
        if (intent == null) return
        NotificationIntents.parseChatSummary(intent)?.let { pendingNotificationChat = it }
        NotificationIntents.parseDestination(intent)?.let { pendingNotificationDestination = it }
        parseGroupInvite(intent)?.let { pendingGroupInviteCode = it }
        com.redcode.im.androidapp.feature.share.SharePayload.fromIntent(this, intent)?.let { pendingShare = it }
    }

    /** 已处理的启动 / 新 Intent 换成不带内容的 MAIN Intent，之后任何读取 getIntent() 的路径都不会再处理一次。 */
    private fun markIntentConsumed() {
        setIntent(android.content.Intent(android.content.Intent.ACTION_MAIN).setClass(this, MainActivity::class.java))
    }

    /** 仅供 instrumentation 验证（审查 #7）：当前待选择会话的分享内容。 */
    internal val pendingShareForTest: com.redcode.im.androidapp.feature.share.SharePayload?
        get() = pendingShare

    /** 仅供 instrumentation 验证：模拟用户取消分享。 */
    internal fun cancelPendingShareForTest() {
        pendingShare = null
    }
}

/** 启动 Intent 是否需要处理（纯逻辑，审查 #7）。 */
internal object LaunchIntentPolicy {
    fun shouldHandleLaunchIntent(
        restoredFromSavedState: Boolean,
        intentFlags: Int,
    ): Boolean = !restoredFromSavedState && intentFlags and android.content.Intent.FLAG_ACTIVITY_LAUNCHED_FROM_HISTORY == 0
}

/** 未选完会话的分享内容跨重建 / 进程回收保存（Uri 授权失效时发送阶段会报读取失败，而不是静默丢失）。 */
internal object ShareSavedState {
    private const val KEY_TEXT = "redcode.share.text"
    private const val KEY_URIS = "redcode.share.uris"
    private const val KEY_MIME = "redcode.share.mime"
    private const val KEY_PRESENT = "redcode.share.present"

    fun save(
        outState: Bundle,
        payload: com.redcode.im.androidapp.feature.share.SharePayload,
    ) {
        outState.putBoolean(KEY_PRESENT, true)
        outState.putString(KEY_TEXT, payload.text)
        outState.putParcelableArrayList(KEY_URIS, ArrayList(payload.uris))
        outState.putString(KEY_MIME, payload.mimeType)
    }

    @Suppress("DEPRECATION")
    fun restore(state: Bundle): com.redcode.im.androidapp.feature.share.SharePayload? {
        if (!state.getBoolean(KEY_PRESENT)) return null
        val uris =
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                state.getParcelableArrayList(KEY_URIS, android.net.Uri::class.java)
            } else {
                state.getParcelableArrayList<android.net.Uri>(KEY_URIS)
            }.orEmpty().filterNotNull()
        return com.redcode.im.androidapp.feature.share.SharePayload(
            text = state.getString(KEY_TEXT),
            uris = uris,
            mimeType = state.getString(KEY_MIME),
        ).takeUnless { it.isEmpty }
    }
}
