package com.redcode.im.androidapp.feature.roomprofile

import androidx.compose.runtime.staticCompositionLocalOf
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.isSystemType
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.reports.REPORT_CONTEXT_MAX_ATTACHMENTS
import com.redcode.im.androidapp.data.reports.REPORT_CONTEXT_MAX_MESSAGES
import com.redcode.im.androidapp.data.reports.REPORT_CONTEXT_MAX_TEXT
import com.redcode.im.androidapp.data.reports.ReportContextAttachment
import com.redcode.im.androidapp.data.reports.ReportContextMessage
import com.redcode.im.androidapp.data.reports.ReportTargetType
import com.redcode.im.androidapp.data.roommedia.RoomMediaRepository
import com.redcode.im.androidapp.data.roomprefs.RoomTranslationPreferenceRepository
import com.redcode.im.androidapp.feature.contacts.ReportContextProvider
import kotlinx.coroutines.flow.first

/**
 * 019 资料页（联系人资料、群资料、聊天信息）共用的服务：定时静音、媒体分段、按会话翻译。
 * 由外壳经 [LocalRoomProfileServices] 提供；为 null（预览 / 内存环境）时这些入口不显示。
 */
class RoomProfileServices(
    val chatRepository: ChatRepository,
    val mediaRepository: RoomMediaRepository,
    val translationPreferences: RoomTranslationPreferenceRepository,
    /** E2EE 或 relay_only 运行时（服务端不保存 / 看不到明文）。 */
    val isLocalOnlyRuntime: suspend () -> Boolean,
)

val LocalRoomProfileServices = staticCompositionLocalOf<RoomProfileServices?> { null }

/**
 * 019 FR-033：E2EE / relay_only 下举报附带的最近消息由客户端从本地缓存组装（≤20 条，按时间正序）；
 * 非 E2EE 返回 null（服务端自行取快照）。user 举报未指定会话时取与对方的私聊。
 */
class LocalReportContextProvider(
    private val chatRepository: ChatRepository,
    private val isLocalOnlyRuntime: suspend () -> Boolean,
) : ReportContextProvider {
    override suspend fun recentMessages(targetType: ReportTargetType, targetId: String, roomId: String?): List<ReportContextMessage>? {
        if (!isLocalOnlyRuntime()) return null
        val resolvedRoomId =
            roomId ?: when (targetType) {
                ReportTargetType.Room -> targetId
                ReportTargetType.User ->
                    chatRepository.chats.first().firstOrNull { it.roomType == ChatRoomType.Direct && it.friendUserId == targetId }?.roomId
            } ?: return null
        return buildReportContextMessages(chatRepository.messages(resolvedRoomId).first())
    }
}

/** 最近 ≤20 条非系统、未删除消息，按时间正序；正文截到 2000 字符，附件只记类型与文件名（≤10）。 */
fun buildReportContextMessages(messages: List<ChatMessage>): List<ReportContextMessage> =
    messages
        .filter { !it.isDeleted && !it.isSystemType && it.status == MessageStatus.Sent }
        .sortedByDescending { it.createdAt }
        .take(REPORT_CONTEXT_MAX_MESSAGES)
        .reversed()
        .map { message ->
            val text = message.text.takeIf { it.isNotBlank() }?.let { value ->
                if (value.codePointCount(0, value.length) <= REPORT_CONTEXT_MAX_TEXT) value
                else value.substring(0, value.offsetByCodePoints(0, REPORT_CONTEXT_MAX_TEXT))
            }
            ReportContextMessage(
                messageId = message.id,
                senderId = message.senderId.takeIf { it.isNotBlank() },
                senderName = message.senderName.takeIf { it.isNotBlank() },
                messageType = message.messageType ?: if (message.parts.any { it.attachment != null }) "mixed" else "text",
                text = text,
                createdAt = message.createdAt.toString(),
                attachments =
                    message.parts
                        .filter { it.attachment != null }
                        .take(REPORT_CONTEXT_MAX_ATTACHMENTS)
                        .map { part ->
                            ReportContextAttachment(
                                type =
                                    when (part.type) {
                                        MessagePartType.Image -> "image"
                                        MessagePartType.Video -> "video"
                                        MessagePartType.Audio -> "audio"
                                        else -> "file"
                                    },
                                name = part.attachment?.name,
                            )
                        },
            )
        }
