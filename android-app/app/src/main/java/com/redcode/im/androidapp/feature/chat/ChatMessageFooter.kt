package com.redcode.im.androidapp.feature.chat

import androidx.annotation.DrawableRes
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.feature.chat.v4.V4BubbleMetaFontSize
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4FontFamily
import com.redcode.im.androidapp.ui.v4.V4Icon

/** 气泡内页脚的送达状态图标。 */
internal enum class MessageDeliveryIcon {
    None,
    Sending,
    Delivered,

    /** 已被他人读到（私聊＝对方已读，群聊＝任一成员已读）：双勾。 */
    Read,
    Failed,
    Interrupted,
}

/**
 * 状态到图标的映射。已删除消息不显示状态；发送中/已送达/已读只对己方消息显示；
 * 失败/中断是本地发送态，沿用旧行为不看 isSelf。已读（[readByOthers]）只对已发送消息生效。
 */
internal fun messageDeliveryIcon(
    isSelf: Boolean,
    isDeleted: Boolean,
    status: MessageStatus,
    readByOthers: Boolean = false,
): MessageDeliveryIcon =
    when {
        isDeleted -> MessageDeliveryIcon.None
        status == MessageStatus.Failed -> MessageDeliveryIcon.Failed
        status == MessageStatus.Interrupted -> MessageDeliveryIcon.Interrupted
        !isSelf -> MessageDeliveryIcon.None
        status == MessageStatus.Pending -> MessageDeliveryIcon.Sending
        status == MessageStatus.Sent && readByOthers -> MessageDeliveryIcon.Read
        status == MessageStatus.Sent -> MessageDeliveryIcon.Delivered
        else -> MessageDeliveryIcon.None
    }

/** 页脚是否画在气泡内：已删除消息没有气泡（v4 为居中胶囊）。投票卡片在 v4 里也在气泡内，页脚随卡片显示。 */
internal fun isMessageFooterInsideBubble(
    isDeleted: Boolean,
    rendersPollCard: Boolean,
): Boolean = !isDeleted && !rendersPollCard

/**
 * v4 状态图标（原型 `statusIcon`）：发送中为时钟，已发送为单勾，已读为双勾（`checks`，与单勾同色）；
 * 失败 / 中断为感叹号——但失败与中断不画在页脚里（原型 `.meta .tick.failed { display: none }`），而是气泡外侧的重发按钮。
 */
@DrawableRes
internal fun messageDeliveryIconRes(icon: MessageDeliveryIcon): Int? =
    when (icon) {
        MessageDeliveryIcon.None -> null
        MessageDeliveryIcon.Sending -> R.drawable.v4_ic_clock
        MessageDeliveryIcon.Delivered -> R.drawable.v4_ic_check
        MessageDeliveryIcon.Read -> R.drawable.v4_ic_checks
        MessageDeliveryIcon.Failed, MessageDeliveryIcon.Interrupted -> R.drawable.v4_ic_alert
    }

/** 页脚里是否显示状态图标：失败 / 中断交给气泡外的重发按钮。 */
internal fun showsDeliveryIconInFooter(icon: MessageDeliveryIcon): Boolean =
    icon == MessageDeliveryIcon.Sending || icon == MessageDeliveryIcon.Delivered || icon == MessageDeliveryIcon.Read

/**
 * 消息页脚（v4，原型 `.meta`）：置顶标记 + “已编辑” + 时间 + 送达状态，同一行、11.5sp，颜色由气泡给出
 * （对方 `--bubble-in-meta`、己方 `--bubble-out-meta`、压在图片上为白色）。
 * 群聊里己方已发送消息的状态勾可点，进入已读详情（v3 行为）。
 */
@Composable
internal fun MessageFooter(
    message: ChatMessage,
    timeText: String,
    isSelf: Boolean,
    isGroup: Boolean,
    metaColor: Color,
    onOpenReads: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val deliveryIcon = messageDeliveryIcon(isSelf, message.isDeleted, message.status, message.readByOthers)
    val deliveredLabel = appString(if (deliveryIcon == MessageDeliveryIcon.Read) R.string.message_read_by_others else R.string.message_delivered)
    val readDetailsLabel = appString(R.string.chat_read_details)
    val style = TextStyle(fontFamily = V4FontFamily, fontSize = V4BubbleMetaFontSize, lineHeight = V4BubbleMetaFontSize)
    Row(
        modifier = modifier,
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        if (message.isPinned) {
            V4Icon(
                R.drawable.v4_ic_pin,
                contentDescription = appString(R.string.message_pinned),
                size = 13.dp,
                tint = metaColor,
                modifier = Modifier.testTag("message-pinned-${message.id}"),
            )
        }
        val retainedLabel = message.retainedNotice?.let { retainedNoticeLabelRes(it) }
        if (retainedLabel != null) {
            // 019 FR-011：保留原文的标注（“已撤回 / 对方已删除聊天记录 / 对方已清空聊天记录”），取代“已编辑”。
            Text(appString(retainedLabel), style = style, color = metaColor, maxLines = 1, modifier = Modifier.testTag("message-retained-${message.id}"))
        } else if (message.isEdited) {
            Text(appString(R.string.message_edited), style = style, color = metaColor, maxLines = 1)
        }
        Text(timeText, style = style, color = metaColor, maxLines = 1, modifier = Modifier.testTag("message-time-${message.id}"))
        val iconRes = messageDeliveryIconRes(deliveryIcon).takeIf { showsDeliveryIconInFooter(deliveryIcon) }
        if (iconRes != null) {
            when (deliveryIcon) {
                MessageDeliveryIcon.Delivered, MessageDeliveryIcon.Read ->
                    if (isGroup) {
                        Box(
                            modifier =
                                Modifier
                                    .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, onClick = onOpenReads)
                                    .testTag("message-reads-${message.id}")
                                    .semantics { contentDescription = readDetailsLabel },
                            contentAlignment = Alignment.Center,
                        ) {
                            V4Icon(
                                iconRes,
                                contentDescription = null,
                                size = 16.dp,
                                tint = metaColor,
                                modifier = if (deliveryIcon == MessageDeliveryIcon.Read) Modifier.testTag("message-read-${message.id}") else Modifier,
                            )
                        }
                    } else {
                        V4Icon(
                            iconRes,
                            contentDescription = deliveredLabel,
                            size = 16.dp,
                            tint = metaColor,
                            modifier = Modifier.testTag(if (deliveryIcon == MessageDeliveryIcon.Read) "message-read-${message.id}" else "message-delivered-${message.id}"),
                        )
                    }
                else ->
                    V4Icon(
                        iconRes,
                        contentDescription = null,
                        size = 14.dp,
                        tint = metaColor,
                        modifier = Modifier.testTag("message-sending-${message.id}"),
                    )
            }
        }
    }
}

/** 019 FR-011：保留原文标注的文案。 */
@androidx.annotation.StringRes
internal fun retainedNoticeLabelRes(notice: com.redcode.im.androidapp.core.model.RetainedNotice): Int =
    when (notice) {
        com.redcode.im.androidapp.core.model.RetainedNotice.Recalled -> R.string.v4_019c_retained_recalled
        com.redcode.im.androidapp.core.model.RetainedNotice.PeerDeletedChat -> R.string.v4_019c_retained_peer_deleted
        com.redcode.im.androidapp.core.model.RetainedNotice.PeerClearedChat -> R.string.v4_019c_retained_peer_cleared
    }
