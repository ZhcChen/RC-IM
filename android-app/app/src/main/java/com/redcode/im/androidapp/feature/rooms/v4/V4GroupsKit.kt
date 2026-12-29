package com.redcode.im.androidapp.feature.rooms.v4

import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.union
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.graphics.painter.Painter
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.discover.QrCodeBitmapGenerator
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome
import com.redcode.im.androidapp.ui.v4.v4AvatarColorIndex
import java.net.HttpURLConnection
import java.net.URL
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

// 群组模块的小组件（原型 `groups.css` 的 `.gx-*`），只在本模块使用；通用组件仍在 `ui/v4/`。

/**
 * 群组子页骨架（原型 `page(back, title, body)`）：分组底色顶栏 + 内容区 + 可选底部按钮区（`.gx-foot`）。
 * [overlay] 放弹层（底部菜单、确认框、轻提示），与页面同一个 Box。
 */
@Composable
internal fun V4GxScaffold(
    title: String?,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    actions: (@Composable RowScope.() -> Unit)? = null,
    foot: (@Composable ColumnScope.() -> Unit)? = null,
    backTag: String = "groups-v4-back",
    overlay: @Composable BoxScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = V4Theme.colors
    V4ShellChrome {
        Box(modifier.fillMaxSize().background(colors.groupedBackground)) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = title,
                    subtitle = subtitle,
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag(backTag)) },
                    actions = actions,
                )
                Column(Modifier.weight(1f).fillMaxWidth().then(if (foot == null) Modifier.imePadding() else Modifier), content = content)
                if (foot != null) {
                    val separator = colors.separator
                    Column(
                        Modifier
                            .fillMaxWidth()
                            .background(if (colors.isDark) Color.Black else colors.bgSecondary)
                            .drawBehind { drawLine(separator, Offset(0f, 0f), Offset(size.width, 0f), 1.dp.toPx()) }
                            // 输入法弹出时底部按钮跟随上移（加群页粘贴链接、建群输入等）。
                            .windowInsetsPadding(androidx.compose.foundation.layout.WindowInsets.ime.union(androidx.compose.foundation.layout.WindowInsets.navigationBars))
                            .padding(start = 16.dp, end = 16.dp, top = 10.dp, bottom = 14.dp),
                        content = foot,
                    )
                }
            }
            overlay()
        }
    }
}

/** 滚动内容末尾的留白（避让导航栏）。 */
@Composable
internal fun V4GxBottomSpacer(height: Dp = 24.dp) {
    Spacer(Modifier.height(height))
    Box(Modifier.navigationBarsPadding())
}

enum class V4GxTagKind { Owner, Admin, Muted, Plain }

/** 标签（原型 `.gx-tag`）：群主 / 管理员 / 禁言 / 状态。 */
@Composable
internal fun V4GxTag(text: String, kind: V4GxTagKind, modifier: Modifier = Modifier, icon: Int? = null) {
    val colors = V4Theme.colors
    val (fg, bg) =
        when (kind) {
            V4GxTagKind.Owner -> colors.accent to colors.accentSoft
            V4GxTagKind.Admin -> colors.success to colors.online.copy(alpha = 0.14f)
            V4GxTagKind.Muted -> colors.danger to colors.danger.copy(alpha = 0.12f)
            V4GxTagKind.Plain -> colors.textSecondary to colors.text.copy(alpha = 0.07f)
        }
    Row(
        modifier.height(20.dp).background(bg, CircleShape).padding(horizontal = 7.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(3.dp),
    ) {
        if (icon != null) V4Icon(icon, contentDescription = null, size = 12.dp, tint = fg)
        Text(text, style = V4Theme.typography.xs.copy(fontSize = 11.sp, fontWeight = FontWeight.SemiBold), color = fg, maxLines = 1)
    }
}

@Composable
internal fun V4GxRoleTag(role: GroupMemberRole, modifier: Modifier = Modifier) {
    when (role) {
        GroupMemberRole.Owner -> V4GxTag(appString(R.string.v4_groups_role_owner), V4GxTagKind.Owner, modifier)
        GroupMemberRole.Admin -> V4GxTag(appString(R.string.v4_groups_role_admin), V4GxTagKind.Admin, modifier)
        GroupMemberRole.Member -> Unit
    }
}

/**
 * 成员行（原型 `memberRow`）：头像 42、主名（备注优先）+ 灰色原昵称、`@账号` 副标题、角色 / 禁言标签、尾部操作。
 */
@Composable
internal fun V4GxMemberRow(
    row: V4GroupMemberRow,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    modifier: Modifier = Modifier,
    divider: Boolean = false,
    subtitle: String? = row.handle,
    leading: (@Composable () -> Unit)? = null,
    trailing: (@Composable () -> Unit)? = null,
    showRoleTag: Boolean = true,
    enabled: Boolean = true,
    onClick: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val title = if (row.isSelf) appString(R.string.v4_groups_member_you, row.title) else row.title
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 58.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4GxDivider(divider, colors.separator, if (leading != null) 104.dp else 68.dp)
            .then(if (onClick != null && enabled) Modifier.clickable(interaction, indication = null, role = Role.Button, onClick = onClick) else Modifier)
            .padding(horizontal = 14.dp, vertical = 8.dp)
            .then(if (!enabled) Modifier.background(Color.Transparent) else Modifier),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        leading?.invoke()
        Box(Modifier.then(if (!enabled) Modifier.background(Color.Transparent) else Modifier)) {
            V4CachedAvatar(CachedAvatarKind.User, row.userId, row.member.avatarObjectKey, row.title, accessToken, avatarCacheRepository, size = 42.dp)
        }
        Column(Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(
                    title,
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = if (enabled) colors.text else colors.textTertiary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false),
                )
                row.originalName?.let {
                    Text(it, style = V4Theme.typography.sm, color = colors.textTertiary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
                }
            }
            if (!subtitle.isNullOrBlank()) {
                Text(subtitle, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
        if (showRoleTag) V4GxRoleTag(row.role)
        if (row.isMuted) V4GxTag(appString(R.string.v4_groups_tag_muted), V4GxTagKind.Muted)
        trailing?.invoke()
    }
}

internal fun Modifier.v4GxDivider(show: Boolean, color: Color, inset: Dp): Modifier =
    if (!show) this else drawBehind {
        drawLine(color, Offset(inset.toPx(), 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
    }

/** 圆形复选（选人页）。 */
@Composable
internal fun V4GxCheck(checked: Boolean, enabled: Boolean = true) {
    Box(Modifier.size(24.dp).then(if (!enabled) Modifier.background(Color.Transparent) else Modifier), contentAlignment = Alignment.Center) {
        V4Check(checked)
    }
}

/** 已选成员条（原型 `pickStrip`）：头像 + 名字，点按移除；空时显示占位文字。 */
@Composable
internal fun V4GxPickStrip(
    selected: List<Triple<String, String, String?>>,
    placeholder: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onRemove: (String) -> Unit,
) {
    val colors = V4Theme.colors
    Box(Modifier.fillMaxWidth().heightIn(min = 76.dp).padding(horizontal = 16.dp, vertical = 6.dp), contentAlignment = Alignment.CenterStart) {
        if (selected.isEmpty()) {
            Text(placeholder, style = V4Theme.typography.sm, color = colors.textTertiary, modifier = Modifier.padding(start = 4.dp))
        } else {
            LazyRow(horizontalArrangement = Arrangement.spacedBy(12.dp), modifier = Modifier.testTag("groups-pick-strip")) {
                items(selected, key = { it.first }) { (id, name, key) ->
                    Column(
                        Modifier.width(56.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { onRemove(id) },
                        horizontalAlignment = Alignment.CenterHorizontally,
                    ) {
                        Box {
                            V4CachedAvatar(CachedAvatarKind.User, id, key, name, accessToken, avatarCacheRepository, size = 46.dp)
                            Box(
                                Modifier.align(Alignment.TopEnd).offset(x = 3.dp, y = (-3).dp).size(18.dp).background(colors.textTertiary, CircleShape),
                                contentAlignment = Alignment.Center,
                            ) { V4Icon(R.drawable.v4_ic_close, contentDescription = null, size = 10.dp, tint = Color.White) }
                        }
                        Text(name, style = V4Theme.typography.xs, color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 4.dp))
                    }
                }
            }
        }
    }
}

enum class V4GxButtonKind { Primary, Soft, Neutral, Danger }

/** 胶囊按钮（原型 `.gx-linkbtns .btn` 高 44；底部 `.gx-foot .btn` 高 50）。 */
@Composable
internal fun V4GxButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    kind: V4GxButtonKind = V4GxButtonKind.Primary,
    icon: Int? = null,
    enabled: Boolean = true,
    large: Boolean = false,
    loading: Boolean = false,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val (bg, fg) =
        when (kind) {
            V4GxButtonKind.Primary -> colors.accent to colors.accentText
            V4GxButtonKind.Soft -> colors.accentSoft to colors.accent
            V4GxButtonKind.Neutral -> colors.neutralFill to colors.text
            V4GxButtonKind.Danger -> colors.danger to Color.White
        }
    val height = if (large) 50.dp else 44.dp
    Row(
        modifier
            .height(height)
            .clip(RoundedCornerShape(height / 2))
            .background(bg.copy(alpha = bg.alpha * if (!enabled) 0.5f else if (pressed) 0.85f else 1f))
            .clickable(interaction, indication = null, enabled = enabled && !loading, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (loading) {
            V4Spinner(size = 16.dp)
        } else if (icon != null) {
            V4Icon(icon, contentDescription = null, size = 18.dp, tint = fg)
        }
        Text(
            text,
            style = (if (large) V4Theme.typography.lg else V4Theme.typography.md).copy(fontWeight = FontWeight.SemiBold),
            color = fg,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

/** 资料页快捷钮（原型 `.quick-actions button`）：分组卡片底色、图标在上文字在下。 */
@Composable
internal fun V4GxQuickAction(icon: Int, label: String, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Column(
        modifier
            .height(62.dp)
            .background(if (pressed) colors.bgHover else colors.sectionBackground, RoundedCornerShape(12.dp))
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        V4Icon(icon, contentDescription = null, size = 22.dp, tint = colors.accent)
        Text(label, style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium), color = colors.accent, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.padding(top = 3.dp, start = 4.dp, end = 4.dp))
    }
}

/** 链接框（原型 `.gx-linkbox`）：链接文字 + 复制图标。 */
@Composable
internal fun V4GxLinkBox(text: String, onCopy: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .height(48.dp)
            .background(if (colors.isDark) colors.text.copy(alpha = 0.08f) else colors.bgSecondary, RoundedCornerShape(12.dp))
            .padding(start = 14.dp, end = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(text, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.Medium), color = colors.text, maxLines = 1, overflow = TextOverflow.MiddleEllipsis, modifier = Modifier.weight(1f).testTag("groups-invite-link-text"))
        Box(
            Modifier.size(40.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onCopy).testTag("groups-invite-link-copy-icon"),
            contentAlignment = Alignment.Center,
        ) { V4Icon(R.drawable.v4_ic_copy, contentDescription = appString(R.string.v4_groups_link_copy), size = 20.dp, tint = colors.accent) }
    }
}

/** 二维码（白底圆角卡片，原型 `.gx-qr`）。 */
@Composable
internal fun V4GxQrCard(payload: String, title: String, roomId: String?, avatarKey: String?, accessToken: String, avatarCacheRepository: AvatarCacheRepository?, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val density = LocalDensity.current
    val sizePx = with(density) { 200.dp.roundToPx() }
    val bitmapState by
        androidx.compose.runtime.produceState<androidx.compose.ui.graphics.ImageBitmap?>(initialValue = null, payload, sizePx) {
            value =
                withContext(Dispatchers.Default) {
                    QrCodeBitmapGenerator.create(payload, sizePx)?.asImageBitmap()
                }
        }
    val bitmap = bitmapState
    Column(modifier.fillMaxWidth(), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(
            Modifier.size(232.dp).background(Color.White, RoundedCornerShape(24.dp)).padding(16.dp).testTag("groups-invite-qr"),
            contentAlignment = Alignment.Center,
        ) {
            if (bitmap != null) Image(bitmap, contentDescription = null, modifier = Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
        }
        Row(Modifier.padding(top = 12.dp, start = 24.dp, end = 24.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            V4CachedAvatar(CachedAvatarKind.Room, roomId, avatarKey, title, accessToken, avatarCacheRepository, size = 28.dp)
            Text(title, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        Text(appString(R.string.v4_groups_link_qr_hint), style = V4Theme.typography.xs, color = colors.textSecondary, modifier = Modifier.padding(top = 4.dp))
    }
}

/** 加群页状态条（原型 `.gx-status` 五种语气）。 */
@Composable
internal fun V4GxStatusBanner(state: V4InviteJoinState, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val warn = colors.nameColors.getOrElse(1) { colors.accent }
    val (fg, bg) =
        when (state.tone) {
            V4InviteJoinState.Tone.Ok -> colors.success to colors.online.copy(alpha = 0.13f)
            V4InviteJoinState.Tone.Info -> colors.accent to colors.accentSoft
            V4InviteJoinState.Tone.Wait, V4InviteJoinState.Tone.Warn -> warn to warn.copy(alpha = 0.13f)
            V4InviteJoinState.Tone.Bad -> colors.danger to colors.danger.copy(alpha = 0.11f)
        }
    Row(
        modifier.fillMaxWidth().padding(horizontal = 16.dp).background(bg, RoundedCornerShape(12.dp)).padding(horizontal = 14.dp, vertical = 12.dp).testTag("groups-join-status-${state.keyStem}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4Icon(state.icon, contentDescription = null, size = 22.dp, tint = fg)
        Column(Modifier.weight(1f)) {
            Text(appString(state.titleRes), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = fg)
            Text(appString(state.textRes), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 2.dp))
        }
    }
}

/** 卡片（原型 `.section` 单独卡片）。 */
@Composable
internal fun V4GxCard(modifier: Modifier = Modifier, content: @Composable ColumnScope.() -> Unit) {
    Column(
        modifier.padding(horizontal = 16.dp).fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(V4Theme.colors.sectionBackground),
        content = content,
    )
}

/** 分组标题（原型 `.section-title`），右侧可带链接按钮。 */
@Composable
internal fun V4GxSectionTitle(text: String, modifier: Modifier = Modifier, action: String? = null, danger: Boolean = false, onAction: (() -> Unit)? = null) {
    val colors = V4Theme.colors
    Row(
        modifier.fillMaxWidth().padding(start = 32.dp, end = 24.dp, top = 14.dp, bottom = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(text.uppercase(), style = V4Theme.typography.sectionTitle, color = colors.textSecondary, modifier = Modifier.weight(1f))
        if (action != null && onAction != null) {
            Text(
                action,
                style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                color = if (danger) colors.danger else colors.accent,
                modifier = Modifier.clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onAction).padding(horizontal = 8.dp, vertical = 4.dp),
            )
        }
    }
}

@Composable
internal fun V4GxFooter(text: String, modifier: Modifier = Modifier) {
    Text(
        text,
        style = V4Theme.typography.xs,
        color = V4Theme.colors.textSecondary,
        modifier = modifier.fillMaxWidth().padding(start = 32.dp, end = 32.dp, top = 6.dp, bottom = 14.dp),
    )
}

/** 空态 / 无结果（居中图标 + 文字）。 */
@Composable
internal fun V4GxEmpty(icon: Int, title: String, modifier: Modifier = Modifier, text: String? = null, action: String? = null, onAction: (() -> Unit)? = null) {
    val colors = V4Theme.colors
    Column(modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 36.dp), horizontalAlignment = Alignment.CenterHorizontally) {
        Box(Modifier.size(64.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(icon, contentDescription = null, size = 30.dp, tint = colors.accent)
        }
        Text(title, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 14.dp))
        if (text != null) Text(text, style = V4Theme.typography.sm, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.padding(top = 6.dp))
        if (action != null && onAction != null) {
            V4GxButton(action, onAction, Modifier.padding(top = 16.dp))
        }
    }
}

/** 群头像：有远程签名地址时下载显示（加群页预览，非成员也能看），否则首字母。 */
@Composable
internal fun V4GxRemoteAvatar(name: String, seed: String, url: String?, size: Dp, modifier: Modifier = Modifier) {
    var painter by remember(url) { mutableStateOf<Painter?>(null) }
    LaunchedEffect(url) {
        painter = url?.let { loadRemoteImage(it) }?.let(::BitmapPainter)
    }
    V4Avatar(name = name, modifier = modifier, size = size, colorIndex = v4AvatarColorIndex(seed), image = painter)
}

// 按像素字节上限计费的 LRU（上限 4MB），避免无上限 ConcurrentHashMap 持续占用堆内存。
private val remoteImageCache =
    object : android.util.LruCache<String, androidx.compose.ui.graphics.ImageBitmap>(4 * 1024 * 1024) {
        override fun sizeOf(key: String, value: androidx.compose.ui.graphics.ImageBitmap): Int =
            (value.width * value.height * 4).coerceAtLeast(1)
    }

private suspend fun loadRemoteImage(url: String): androidx.compose.ui.graphics.ImageBitmap? {
    if (!url.startsWith("https://") && !url.startsWith("http://")) return null
    remoteImageCache.get(url)?.let { return it }
    return withContext(Dispatchers.IO) {
        runCatching {
            val connection = (URL(url).openConnection() as HttpURLConnection).apply {
                connectTimeout = 8000
                readTimeout = 8000
            }
            try {
                if (connection.responseCode !in 200..299) return@runCatching null
                val bytes = connection.inputStream.use { input -> input.readNBytesCompat(2 * 1024 * 1024) } ?: return@runCatching null
                val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
                if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return@runCatching null
                var sample = 1
                while (bounds.outWidth / sample > 512 || bounds.outHeight / sample > 512) {
                    sample *= 2
                }
                val opts = BitmapFactory.Options().apply { inSampleSize = sample }
                BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)?.asImageBitmap()
            } finally {
                connection.disconnect()
            }
        }.getOrNull()?.also { remoteImageCache.put(url, it) }
    }
}

private fun java.io.InputStream.readNBytesCompat(limit: Int): ByteArray? {
    val out = java.io.ByteArrayOutputStream()
    val buffer = ByteArray(16 * 1024)
    var total = 0
    while (true) {
        val read = read(buffer)
        if (read < 0) break
        total += read
        if (total > limit) return null
        out.write(buffer, 0, read)
    }
    return out.toByteArray()
}
