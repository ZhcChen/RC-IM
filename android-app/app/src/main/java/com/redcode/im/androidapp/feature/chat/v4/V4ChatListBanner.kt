package com.redcode.im.androidapp.feature.chat.v4

import android.content.Context
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.permissions.rememberNotificationPermissionAccess
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme

/** 关闭“通知已关闭”横幅后多久再出现（7 天），避免每次进入列表都打扰。 */
internal const val V4_NOTIFY_BANNER_SNOOZE_MILLIS = 7L * 24 * 60 * 60 * 1000

/**
 * 011 T052：会话列表顶部“通知已关闭”横幅（原型 chatlist.js `.cl-banner`）。系统通知未开启、且最近 7 天内没有关闭过时显示。
 */
internal fun v4ShowNotificationsOffBanner(notificationsAllowed: Boolean, dismissedAtMillis: Long, nowMillis: Long): Boolean =
    !notificationsAllowed && (dismissedAtMillis <= 0L || nowMillis - dismissedAtMillis !in 0 until V4_NOTIFY_BANNER_SNOOZE_MILLIS)

/** 原型 `.clb-ic.warn` 的橙色。 */
private val V4_BANNER_WARN = androidx.compose.ui.graphics.Color(0xFFFF9500)

private const val BANNER_PREFS = "v4_chat_list_banners"
private const val KEY_NOTIFY_DISMISSED_AT = "notify_dismissed_at"

/** 横幅本身：点按去开启通知（运行时授权或系统设置），右侧 × 关闭 7 天。不需要显示时不占位。 */
@Composable
internal fun V4NotificationsOffBanner(modifier: Modifier = Modifier) {
    val context = LocalContext.current
    val access = rememberNotificationPermissionAccess()
    val prefs = remember(context) { context.applicationContext.getSharedPreferences(BANNER_PREFS, Context.MODE_PRIVATE) }
    var dismissedAt by remember(prefs) { mutableLongStateOf(prefs.getLong(KEY_NOTIFY_DISMISSED_AT, 0L)) }
    if (!v4ShowNotificationsOffBanner(access.state.notificationsAllowed, dismissedAt, System.currentTimeMillis())) return
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .padding(horizontal = 10.dp, vertical = 6.dp)
            .clip(RoundedCornerShape(16.dp))
            .background(colors.bgSecondary)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = access.requestOrOpenSettings)
            .padding(start = 12.dp, end = 4.dp, top = 10.dp, bottom = 10.dp)
            .testTag("chat-list-notify-banner"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Box(Modifier.size(36.dp).background(V4_BANNER_WARN, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(R.drawable.v4_ic_bell, contentDescription = null, tint = androidx.compose.ui.graphics.Color.White, size = 20.dp)
        }
        Column(Modifier.weight(1f)) {
            Text(appString(R.string.v4_t052_banner_notify_title), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1)
            Text(
                appString(R.string.v4_t052_banner_notify_text),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
        Box(
            Modifier
                .size(40.dp)
                .clip(CircleShape)
                .clickable(role = Role.Button) {
                    val now = System.currentTimeMillis()
                    prefs.edit().putLong(KEY_NOTIFY_DISMISSED_AT, now).apply()
                    dismissedAt = now
                }
                .testTag("chat-list-notify-banner-close"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.v4_t052_banner_close), tint = colors.textSecondary, size = 18.dp)
        }
    }
}
