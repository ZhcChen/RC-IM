package com.redcode.im.androidapp.realtime

import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.longOrNull

/**
 * 服务端 `typing_update`：某位成员在某会话开始 / 停止输入。
 * [expiresInMs] 为服务端给出的有效期（开始输入时 6000，停止时 0）；缺省或非正数时由接收方按默认有效期处理。
 */
data class TypingUpdate(
    val roomId: String,
    val userId: String,
    val isTyping: Boolean,
    val expiresInMs: Long = 0,
) {
    companion object {
        fun from(payload: JsonObject): TypingUpdate? {
            val roomId = payload.text("room_id") ?: return null
            val userId = payload.text("user_id") ?: return null
            val isTyping = (payload["is_typing"] as? JsonPrimitive)?.booleanOrNull ?: return null
            val expires = (payload["expires_in_ms"] as? JsonPrimitive)?.longOrNull ?: 0L
            return TypingUpdate(roomId = roomId, userId = userId, isTyping = isTyping, expiresInMs = expires)
        }

        private fun JsonObject.text(key: String): String? =
            (this[key] as? JsonPrimitive)?.takeIf { it.isString }?.contentOrNull?.trim()?.takeIf { it.isNotEmpty() }
    }
}

/** 实时事件处理器 -> 打开中的会话页：“正在输入”只是瞬时状态，不落库，没有订阅者时直接丢弃。 */
object TypingSignals {
    private val signals =
        MutableSharedFlow<TypingUpdate>(extraBufferCapacity = 64, onBufferOverflow = BufferOverflow.DROP_OLDEST)

    val events: SharedFlow<TypingUpdate> = signals.asSharedFlow()

    fun emit(update: TypingUpdate) {
        signals.tryEmit(update)
    }
}
