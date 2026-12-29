package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * “对方已删除你”（011 T049，原型 `chat.js` `removed`：中文特供版 `notice-bar` + `blocked-bar`）：
 * 仅私聊、开通 `chat.peer_history_view` 且服务端返回 `removed_by_peer` 时锁定；对方已注销的锁定优先（见 019 FR-015）。
 */
fun v4PeerRemovedYouLock(roomType: ChatRoomType, peerHistoryView: Boolean, removedByPeer: Boolean, peerAccountDeleted: Boolean): Boolean =
    roomType == ChatRoomType.Direct && peerHistoryView && removedByPeer && !peerAccountDeleted

/** 顶部提示条（原型 `.notice-bar`）：红色信息图标 + 粗体“对方已删除你” · 说明。 */
@Composable
fun V4PeerRemovedBanner(modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val separator = colors.separator
    val title = appString(R.string.v4_011m_peer_removed_title)
    val text = appString(R.string.v4_011m_peer_removed_text)
    Row(
        modifier
            .fillMaxWidth()
            .background(colors.bg)
            .drawBehind { drawLine(separator, Offset(0f, size.height - 0.5.dp.toPx()), Offset(size.width, size.height - 0.5.dp.toPx()), 1.dp.toPx()) }
            .padding(horizontal = 14.dp, vertical = 10.dp)
            .testTag("peer-removed-banner"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        V4Icon(R.drawable.v4_ic_info, contentDescription = null, size = 18.dp, tint = colors.danger)
        Text(
            buildAnnotatedString {
                withStyle(SpanStyle(color = colors.danger, fontWeight = FontWeight.SemiBold)) { append(title) }
                append(" · ")
                append(text)
            },
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
        )
    }
}

/** 输入栏位置（原型 `.blocked-bar`）：不显示输入框，只有居中的红色“删除聊天”。 */
@Composable
fun V4PeerRemovedComposer(onDeleteChat: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val separator = colors.separator
    Box(
        modifier
            .fillMaxWidth()
            .background(colors.bg)
            .drawBehind { drawLine(separator, Offset(0f, 0f), Offset(size.width, 0f), 1.dp.toPx()) }
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onDeleteChat)
            .heightIn(min = 48.dp)
            .padding(top = 14.dp, bottom = 18.dp)
            .testTag("peer-removed-delete-chat"),
        contentAlignment = Alignment.Center,
    ) {
        Text(
            appString(R.string.v4_011m_peer_removed_delete_chat),
            style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium),
            color = colors.danger,
        )
    }
}
