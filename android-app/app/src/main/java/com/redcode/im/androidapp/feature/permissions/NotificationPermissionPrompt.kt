package com.redcode.im.androidapp.feature.permissions

import android.os.Build
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import com.redcode.im.androidapp.BuildConfig
import com.redcode.im.androidapp.feature.system.V4PermissionGuide
import com.redcode.im.androidapp.feature.system.V4PermissionGuideDialog
import com.redcode.im.androidapp.feature.system.V4PermissionKind
import com.redcode.im.androidapp.feature.system.V4PermissionState

/**
 * 登录后首次进入主界面时的通知权限提示：
 * 首次 -> 系统权限对话框（Android 13+）；被拒绝/系统层关闭 -> 引导对话框，可跳转系统通知设置；
 * 冷却策略见 [decideNotificationPrompt]。每次进入主界面最多判定一次。
 */
@Composable
fun NotificationPermissionPrompt(
    appNotificationsEnabled: Boolean,
    modifier: Modifier = Modifier,
    store: NotificationPromptStore? = null,
) {
    val context = LocalContext.current
    val access = rememberNotificationPermissionAccess()
    val promptStore = store ?: remember(context) { SharedPreferencesNotificationPromptStore(context) }
    var evaluated by rememberSaveable { mutableStateOf(false) }
    var guideVisible by rememberSaveable { mutableStateOf(false) }

    LaunchedEffect(Unit) {
        if (evaluated) return@LaunchedEffect
        evaluated = true
        val now = System.currentTimeMillis()
        val runtimeRequestedBefore =
            context.applicationContext.getSharedPreferences("notification_permission_access", android.content.Context.MODE_PRIVATE)
                .getBoolean("requested", false)
        val decision =
            decideNotificationPrompt(
                sdk = Build.VERSION.SDK_INT,
                notificationsAllowed = access.state.notificationsAllowed,
                appNotificationsEnabled = appNotificationsEnabled,
                runtimeRequestedBefore = runtimeRequestedBefore,
                record = promptStore.read(),
                nowMillis = now,
                versionCode = BuildConfig.VERSION_CODE,
            )
        when (decision) {
            NotificationPromptDecision.None -> Unit
            NotificationPromptDecision.RequestRuntimePermission -> {
                promptStore.write(NotificationPromptRecord(now, BuildConfig.VERSION_CODE))
                access.requestOrOpenSettings()
            }
            NotificationPromptDecision.ShowSettingsGuide -> {
                promptStore.write(NotificationPromptRecord(now, BuildConfig.VERSION_CODE))
                guideVisible = true
            }
        }
    }

    if (guideVisible && !access.state.notificationsAllowed) {
        // 011 T031：被拒 / 系统层关闭后的引导由 v4 整页引导承载（判定与 7 天冷却不变）。
        val guide =
            V4PermissionGuide.make(
                V4PermissionKind.Notification,
                if (access.state.opensSettings) V4PermissionState.Denied else V4PermissionState.NotDetermined,
            )
        if (guide != null) {
            V4PermissionGuideDialog(
                guide = guide,
                onAction = {
                    guideVisible = false
                    access.requestOrOpenSettings()
                },
                onDismiss = { guideVisible = false },
            )
        }
    }
}
