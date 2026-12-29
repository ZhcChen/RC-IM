package com.redcode.im.androidapp.feature.notifications

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.memberFallbackDisplayName
import com.redcode.im.androidapp.core.model.MessageCompatibility
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.jsonPrimitive

object NotificationMessageParser {
    fun fromWebSocket(payload: JsonObject, chats: List<ChatSummary> = emptyList()): NotificationMessage? {
        val roomId = payload.string("room_id") ?: return null
        val knownChat = chats.firstOrNull { it.roomId == roomId }
        val messageId = payload.string("message_id") ?: payload.string("id")
        val messageType = payload.string("message_type")
        val isSystemMessage = messageType.equals("system", ignoreCase = true)
        val senderName =
            if (isSystemMessage) {
                ""
            } else if (GroupMemberProfilePrivacy.adminOnly) {
                // 「群成员资料仅群主/管理员可见」开启：不回落到账号（服务端 sender_name 可能就是账号），昵称为空时显示 userId 前 8 位。
                memberFallbackDisplayName(
                    nickname = payload.firstNotBlank("sender_nickname"),
                    username = null,
                    userId = payload.firstNotBlank("sender_id"),
                    adminOnly = true,
                )
            } else {
                payload.firstNotBlank(
                    "sender_nickname",
                    "sender_name",
                    "sender_username",
                    "sender_id",
                )
            }
        val text =
            payload.string("content")
                ?: payload.string("text")
                ?: payload.unknownTypeFallbackText(messageType)
                ?: AppText.string(R.string.g1_notification_new_message_generic)
        return NotificationMessage(
            roomId = roomId,
            roomType = when (knownChat?.roomType) {
                ChatRoomType.Direct -> "private"
                ChatRoomType.Group -> "group"
                else -> payload.string("room_type") ?: "group"
            },
            chatName =
                knownChat?.title?.takeIf { it.isNotBlank() }
                    ?: payload.string("chat_name")
                    ?: payload.string("title")
                    ?: if (isSystemMessage) AppText.string(R.string.g1_notification_system_message) else AppText.string(R.string.g1_notification_new_message),
            senderName = senderName,
            text = text,
            messageId = messageId,
            senderId = payload.string("sender_id"),
            messageType = messageType,
        )
    }

    /** FR-050：消息或部件类型本版本不认识且没有正文时，通知显示统一“不支持”占位。 */
    private fun JsonObject.unknownTypeFallbackText(messageType: String?): String? {
        val parts = (this["parts"] as? JsonArray).orEmpty().mapNotNull { it as? JsonObject }
        val unknown =
            !MessageCompatibility.isKnownMessageType(messageType) ||
                parts.any { !MessageCompatibility.isKnownPartType(it.string("part_type") ?: it.string("type")) }
        if (!unknown) return null
        return parts.firstNotNullOfOrNull { it.string("text") } ?: MessageCompatibility.unsupportedText()
    }

    private fun JsonObject.string(key: String): String? =
        this[key]
            ?.takeIf { it !is JsonPrimitive || it.contentOrNull != "null" }
            ?.jsonPrimitive
            ?.contentOrNull
            ?.takeIf { it.isNotBlank() }

    private fun JsonObject.firstNotBlank(vararg keys: String): String =
        keys.firstNotNullOfOrNull { key -> string(key) }.orEmpty()
}
