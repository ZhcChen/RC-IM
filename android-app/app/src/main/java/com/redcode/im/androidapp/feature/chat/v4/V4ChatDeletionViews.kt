package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme

// 019 FR-015：对方已注销账号时的聊天页提示（顶部常驻提示 + 输入栏位置的禁用说明）与群聊发送者“已注销”标注。

/** 顶部常驻提示“对方已注销账号”（贴在顶栏下方，样式同群公告条）。 */
@Composable
fun V4PeerAccountDeletedBanner(modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .heightIn(min = 40.dp)
            .background(colors.bgSecondary)
            .padding(horizontal = 12.dp, vertical = 8.dp)
            .testTag("peer-account-deleted-banner"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        V4Icon(R.drawable.v4_ic_info, contentDescription = null, size = 18.dp, tint = colors.textSecondary)
        Text(appString(R.string.v4_019c_peer_account_deleted), style = V4Theme.typography.sm, color = colors.textSecondary)
    }
}

/** 输入栏位置：禁用说明（不显示输入框、语音与附件入口）。 */
@Composable
fun V4PeerAccountDeletedComposer(modifier: Modifier = Modifier) {
    V4ComposerUnavailable(appString(R.string.v4_019c_peer_account_deleted_send), "peer-account-deleted-composer", modifier)
}

/** 011 T044 / T045：群聊不可发送（已被移出 / 全员禁言 / 本人被禁言），与“对方已注销”同一输入栏样式。 */
@Composable
fun V4GroupComposerBlocked(block: com.redcode.im.androidapp.feature.chat.GroupComposerBlock, modifier: Modifier = Modifier) {
    val text =
        when (block) {
            com.redcode.im.androidapp.feature.chat.GroupComposerBlock.RemovedFromGroup -> appString(R.string.v4_chat_group_removed_composer)
            com.redcode.im.androidapp.feature.chat.GroupComposerBlock.GlobalMute -> appString(R.string.v4_chat_group_global_mute_composer)
            com.redcode.im.androidapp.feature.chat.GroupComposerBlock.SelfMuted -> appString(R.string.server_msg_you_are_muted)
        }
    V4ComposerUnavailable(text, "group-composer-blocked", modifier)
}

@Composable
private fun V4ComposerUnavailable(text: String, tag: String, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(
        modifier
            .fillMaxWidth()
            .padding(start = 12.dp, end = 12.dp, top = 8.dp, bottom = 16.dp)
            .heightIn(min = 52.dp)
            .background(colors.controlTrack, RoundedCornerShape(26.dp))
            .padding(horizontal = 16.dp, vertical = 8.dp)
            .testTag(tag),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.Center,
    ) {
        Text(
            text,
            style = V4Theme.typography.sm,
            color = colors.textSecondary,
            textAlign = TextAlign.Center,
        )
    }
}

/** 群聊发送者名后加“（已注销）”（[deleted] 来自服务端 `sender_account_deleted`）。 */
fun String.withAccountDeletedTag(deleted: Boolean): String =
    if (!deleted || isBlank()) this else AppText.string(R.string.v4_019c_name_account_deleted, this)
