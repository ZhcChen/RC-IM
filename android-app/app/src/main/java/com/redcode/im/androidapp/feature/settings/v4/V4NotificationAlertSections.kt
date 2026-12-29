package com.redcode.im.androidapp.feature.settings.v4

import android.content.Context
import android.content.Intent
import android.os.Build
import android.provider.Settings
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.notifications.MessageAlertChannel
import com.redcode.im.androidapp.feature.notifications.NotificationAlertStore
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section

// 011 T050 通知设置（原型 settings.js「声音与振动 / 应用内提醒 / 未读角标」）：本机提醒方式，存 NotificationAlertStore。

@Composable
internal fun V4NotificationAlertSections() {
    val context = LocalContext.current
    NotificationAlertStore.install(context)
    val alerts by NotificationAlertStore.preferences.collectAsStateWithLifecycle()
    V4Section(title = appString(R.string.v4_t050_notif_sound_section)) {
        V4ListRow(
            label = appString(R.string.v4_t050_notif_sound),
            trailing = V4RowTrailing.Switch(alerts.sound) { enabled -> NotificationAlertStore.update { it.copy(sound = enabled) } },
            modifier = Modifier.testTag("toggle-notification-sound"),
        )
        if (alerts.sound) {
            // Android 8+ 的提示音属于通知渠道，由系统渠道设置页选择（应用内不重复做铃声列表）。
            V4ListRow(
                label = appString(R.string.v4_t050_notif_tone),
                trailing = V4RowTrailing.Value(appString(R.string.v4_t050_notif_tone_system), chevron = true),
                divider = true,
                modifier = Modifier.testTag("notification-tone"),
                onClick = { openChannelSettings(context, MessageAlertChannel.of(alerts.sound, alerts.vibrate)) },
            )
        }
        V4ListRow(
            label = appString(R.string.v4_t050_notif_vibrate),
            trailing = V4RowTrailing.Switch(alerts.vibrate) { enabled -> NotificationAlertStore.update { it.copy(vibrate = enabled) } },
            divider = true,
            modifier = Modifier.testTag("toggle-notification-vibrate"),
        )
    }
    V4Section(title = appString(R.string.v4_t050_notif_in_app_section), footer = appString(R.string.v4_t050_notif_in_app_footer)) {
        V4ListRow(
            label = appString(R.string.v4_t050_notif_in_app_banner),
            trailing = V4RowTrailing.Switch(alerts.inAppBanner) { enabled -> NotificationAlertStore.update { it.copy(inAppBanner = enabled) } },
            modifier = Modifier.testTag("toggle-notification-in-app-banner"),
        )
        V4ListRow(
            label = appString(R.string.v4_t050_notif_in_app_sound),
            trailing = V4RowTrailing.Switch(alerts.inAppSound) { enabled -> NotificationAlertStore.update { it.copy(inAppSound = enabled) } },
            enabled = alerts.inAppBanner,
            divider = true,
            modifier = Modifier.testTag("toggle-notification-in-app-sound"),
        )
    }
    V4Section(title = appString(R.string.v4_t050_notif_badge_section)) {
        V4ListRow(
            label = appString(R.string.v4_t050_notif_badge_muted),
            trailing = V4RowTrailing.Switch(alerts.badgeIncludesMuted) { enabled -> NotificationAlertStore.update { it.copy(badgeIncludesMuted = enabled) } },
            modifier = Modifier.testTag("toggle-notification-badge-muted"),
        )
    }
}

private fun openChannelSettings(
    context: Context,
    channel: MessageAlertChannel,
) {
    val intent =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            Intent(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS)
                .putExtra(Settings.EXTRA_APP_PACKAGE, context.packageName)
                .putExtra(Settings.EXTRA_CHANNEL_ID, channel.id)
        } else {
            Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, android.net.Uri.fromParts("package", context.packageName, null))
        }
    runCatching { context.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
}
