package com.redcode.im.androidapp.feature.settings.v4

import android.content.ClipData
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.SettingsDocumentKind
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import kotlinx.coroutines.launch

/**
 * v4 “我的”Tab（原型 `profileView`）：头像 96 + 昵称 + @账号（整块进个人资料）、快捷操作（编辑资料 / 二维码）、
 * 账号信息（手机号、@用户名，点按复制；用户名行带二维码按钮）、收藏夹 / 已登录设备 / 账号与安全、用户协议 / 隐私政策。
 * 原型的“在线”状态、简介、“复制链接”与头像菜单 v3 没有对应能力，不做（与 iOS 一致）。
 */
@Composable
internal fun V4MinePage(
    currentUser: AuthUser,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    deviceCount: Int?,
    topBar: @Composable () -> Unit,
    bottomInset: Dp,
    onOpenProfile: () -> Unit,
    onOpenMyQr: () -> Unit,
    onOpenFavorites: () -> Unit,
    onOpenDevices: () -> Unit,
    onOpenAccount: () -> Unit,
    onOpenDocument: (SettingsDocumentKind) -> Unit,
    serverPhone: String? = null,
) {
    val colors = V4Theme.colors
    val toast = rememberV4ToastState()
    val clipboard = LocalClipboard.current
    val scope = rememberCoroutineScope()
    val phone = V4MineInfo.phone(currentUser.accountName, serverPhone)
    val handle = V4MineInfo.handle(currentUser.accountName)
    val phoneLabel = appString(R.string.v4_mine_phone)
    val usernameLabel = appString(R.string.v4_mine_username)
    val phoneCopied = appString(R.string.v4_ct_copied, phoneLabel)
    val usernameCopied = appString(R.string.v4_ct_copied, usernameLabel)
    fun copy(text: String, label: String) {
        scope.launch { clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("plain text", text))) }
        toast.show(if (label == phoneLabel) phoneCopied else usernameCopied)
    }
    Box(Modifier.testTag("mine-screen")) {
        V4StScaffold(title = "", onBack = null, topBar = topBar, bottomInset = bottomInset) {
            Column(
                Modifier
                    .fillMaxWidth()
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onOpenProfile)
                    .padding(top = 4.dp, bottom = 16.dp)
                    .testTag("mine-profile"),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                V4CachedAvatar(CachedAvatarKind.CurrentUser, currentUser.id, currentUser.avatarObjectKey, currentUser.displayName, accessToken, avatarCacheRepository, size = 96.dp)
                Text(
                    currentUser.displayName,
                    style = V4Theme.typography.xxl.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 8.dp, start = 32.dp, end = 32.dp),
                )
                handle?.let { Text(it, style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1) }
            }
            Row(Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, bottom = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                V4MineQuickAction(R.drawable.v4_ic_pencil, appString(R.string.edit), "mine-quick-edit", onOpenProfile, Modifier.weight(1f))
                V4MineQuickAction(R.drawable.v4_ic_qr, appString(R.string.show_my_qr_code), "mine-quick-qr", onOpenMyQr, Modifier.weight(1f))
            }
            if (phone != null || handle != null) {
                V4Section {
                    phone?.let { V4MineInfoRow(it, phoneLabel, link = false, divider = false, testTag = "mine-info-phone", onClick = { copy(it, phoneLabel) }) }
                    handle?.let {
                        V4MineInfoRow(
                            it,
                            usernameLabel,
                            link = true,
                            divider = phone != null,
                            testTag = "mine-info-username",
                            onClick = { copy(currentUser.accountName.trim(), usernameLabel) },
                            onQr = onOpenMyQr,
                        )
                    }
                }
            }
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_star, V4IconTint.Purple, appString(R.string.my_favorites), modifier = Modifier.testTag("mine-favorites"), onClick = onOpenFavorites)
                V4SettingsRow(
                    R.drawable.v4_ic_devices,
                    V4IconTint.Orange,
                    appString(R.string.login_devices),
                    trailing = deviceCount?.let { V4RowTrailing.Value(it.toString(), chevron = true) } ?: V4RowTrailing.Chevron,
                    divider = true,
                    modifier = Modifier.testTag("mine-devices"),
                    onClick = onOpenDevices,
                )
                V4SettingsRow(R.drawable.v4_ic_shield, V4IconTint.Yellow, appString(R.string.account_security), divider = true, modifier = Modifier.testTag("mine-account-security"), onClick = onOpenAccount)
            }
            V4Section {
                V4SettingsRow(R.drawable.v4_ic_file, V4IconTint.Gray, appString(R.string.legal_user_agreement_title), modifier = Modifier.testTag("mine-user-agreement"), onClick = { onOpenDocument(SettingsDocumentKind.UserAgreement) })
                V4SettingsRow(R.drawable.v4_ic_lock, V4IconTint.Gray, appString(R.string.legal_privacy_policy_title), divider = true, modifier = Modifier.testTag("mine-privacy-policy"), onClick = { onOpenDocument(SettingsDocumentKind.PrivacyPolicy) })
            }
        }
        V4ToastHost(toast)
    }
}

@Composable
private fun V4MineQuickAction(icon: Int, label: String, tag: String, onClick: () -> Unit, modifier: Modifier) {
    Column(
        modifier
            .height(58.dp)
            .background(V4Theme.colors.sectionBackground, RoundedCornerShape(12.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .testTag(tag),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        V4Icon(icon, contentDescription = null, tint = V4Theme.colors.accent)
        Text(label, style = V4Theme.typography.xs, color = V4Theme.colors.accent, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

/** 账号信息行（原型 `.cell.plain`：值在上、标签在下）。 */
@Composable
private fun V4MineInfoRow(value: String, label: String, link: Boolean, divider: Boolean, testTag: String, onClick: () -> Unit, onQr: (() -> Unit)? = null) {
    val colors = V4Theme.colors
    Row(
        Modifier
            .fillMaxWidth()
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .drawBehind { if (divider) drawLine(colors.separator, Offset(14.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx()) }
            .padding(horizontal = 14.dp, vertical = 9.dp)
            .testTag(testTag),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(value, style = V4Theme.typography.md, color = if (link) colors.link else colors.text, maxLines = 1)
            Text(label, style = V4Theme.typography.sm, color = colors.textSecondary)
        }
        if (onQr != null) {
            Box(
                Modifier.size(36.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onQr).testTag("mine-my-qr-inline"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_qr, contentDescription = appString(R.string.show_my_qr_code), size = 20.dp, tint = colors.accent)
            }
        }
    }
}
