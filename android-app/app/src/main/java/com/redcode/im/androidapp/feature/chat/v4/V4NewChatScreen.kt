package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome

/**
 * 新建聊天：选择联系人（原型 `new-chat`）。顶栏“取消”+ 标题，搜索（备注 / 昵称 / 用户名），
 * 快捷入口（新建群组 / 添加好友 / 扫一扫），联系人按显示名首字母分段；点联系人直接进入私聊。
 */
@Composable
fun V4NewChatScreen(
    contacts: List<Contact>,
    onlineUserIds: Set<String>,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    /** 打开与该联系人的私聊；失败时回调 `onFailed(文案)`。 */
    onOpenContact: (contact: Contact, onFailed: (String) -> Unit) -> Unit,
    onNewGroup: () -> Unit,
    onAddFriend: () -> Unit,
    onScan: () -> Unit,
    onBack: () -> Unit,
) {
    val colors = V4Theme.colors
    var query by rememberSaveable { mutableStateOf("") }
    val sections = remember(contacts, query) { v4NewChatSections(contacts, query) }
    val toast = rememberV4ToastState()
    val onlineLabel = appString(R.string.presence_online)
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.bg).testTag("new-chat")) {
            Column(Modifier.fillMaxSize().imePadding()) {
                V4TopBar(
                    title = appString(R.string.v4_nav_new_chat),
                    navigation = {
                        V4RoundButton(onClick = onBack, text = appString(R.string.v4_action_cancel), modifier = Modifier.testTag("new-chat-cancel"))
                    },
                )
                V4SearchField(
                    value = query,
                    onValueChange = { query = it },
                    placeholder = appString(R.string.v4_new_chat_search_hint),
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp).testTag("new-chat-search"),
                )
                LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 40.dp)) {
                    item(key = "actions") {
                        Column(Modifier.padding(bottom = 6.dp)) {
                            V4NewChatAction(R.drawable.v4_ic_users, appString(R.string.v4_nav_new_group), divider = false, tag = "new-chat-group", onClick = onNewGroup)
                            V4NewChatAction(R.drawable.v4_ic_user_plus, appString(R.string.add_friend), divider = true, tag = "new-chat-add-friend", onClick = onAddFriend)
                            V4NewChatAction(R.drawable.v4_ic_scan, appString(R.string.scan), divider = true, tag = "new-chat-scan", onClick = onScan)
                        }
                    }
                    when {
                        contacts.isEmpty() ->
                            item(key = "empty") {
                                V4EmptyState(
                                    title = appString(R.string.v4_new_chat_empty_title),
                                    text = appString(R.string.v4_new_chat_empty_text),
                                    icon = R.drawable.v4_ic_user,
                                    actionLabel = appString(R.string.add_friend),
                                    onAction = onAddFriend,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("new-chat-empty"),
                                )
                            }
                        sections.isEmpty() ->
                            item(key = "no-match") {
                                V4EmptyState(
                                    title = appString(R.string.v4_new_chat_no_match_title),
                                    text = appString(R.string.v4_new_chat_no_match_text, query.trim()),
                                    icon = R.drawable.v4_ic_search,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("new-chat-no-match"),
                                )
                            }
                        else ->
                            sections.forEach { section ->
                                item(key = "letter-${section.letter}") {
                                    Text(
                                        section.letter,
                                        style = V4Theme.typography.sectionTitle,
                                        color = colors.textSecondary,
                                        modifier = Modifier
                                            .fillMaxWidth()
                                            .background(colors.bgSecondary)
                                            .padding(horizontal = 16.dp, vertical = 4.dp),
                                    )
                                }
                                items(section.contacts, key = { "contact-${it.userId}" }) { contact ->
                                    V4NewChatContactRow(
                                        contact = contact,
                                        online = contact.userId in onlineUserIds,
                                        onlineLabel = onlineLabel,
                                        divider = contact.userId != section.contacts.first().userId,
                                        accessToken = accessToken,
                                        avatarCacheRepository = avatarCacheRepository,
                                        onClick = { onOpenContact(contact) { message -> toast.show(message) } },
                                    )
                                }
                            }
                    }
                    item(key = "nav-space") { Box(Modifier.navigationBarsPadding()) }
                }
            }
            V4ToastHost(toast)
        }
    }
}

@Composable
private fun V4NewChatAction(icon: Int, label: String, divider: Boolean, tag: String, onClick: () -> Unit) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val separator = colors.separator
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 46.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .drawBehind {
                if (divider) drawLine(separator, Offset(56.dp.toPx(), 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
            }
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp)
            .testTag(tag),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Box(Modifier.padding(horizontal = 3.dp)) { V4Icon(icon, contentDescription = null, tint = colors.accent) }
        Text(label, style = V4Theme.typography.md, color = colors.accent, maxLines = 1)
    }
}

/** 联系人行（原型 `.cell.member`）：头像 42，备注优先并在其后以次要色带出原昵称，下方为在线状态或账号。 */
@Composable
private fun V4NewChatContactRow(
    contact: Contact,
    online: Boolean,
    onlineLabel: String,
    divider: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onClick: () -> Unit,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val separator = colors.separator
    val primary = contact.v4PrimaryName
    val hasRemark = primary != contact.displayName
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .heightIn(min = 56.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .drawBehind {
                if (divider) drawLine(separator, Offset(68.dp.toPx(), 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
            }
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 7.dp)
            .testTag("new-chat-contact-${contact.userId}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(
            kind = CachedAvatarKind.User,
            entityId = contact.userId,
            objectKey = contact.avatarObjectKey,
            avatarUrl = contact.avatarUrl,
            name = primary,
            token = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            size = 42.dp,
            online = online,
        )
        Column(Modifier.weight(1f)) {
            Text(
                buildAnnotatedString {
                    append(primary)
                    if (hasRemark) withStyle(SpanStyle(color = colors.textSecondary, fontWeight = FontWeight.Normal)) { append("  ${contact.displayName}") }
                },
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            // 副标题：在线状态优先，其次个性签名；不显示账号（账号可能是手机号）。
            val subtitle = if (online) onlineLabel else contact.signature?.trim().orEmpty()
            if (subtitle.isNotEmpty()) {
                Text(
                    subtitle,
                    style = V4Theme.typography.sm,
                    color = if (online) colors.accent else colors.textSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
    }
}
