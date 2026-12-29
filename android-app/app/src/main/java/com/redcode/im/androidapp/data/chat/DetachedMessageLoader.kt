package com.redcode.im.androidapp.data.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.network.NetworkFailure

/** 按消息定位时取的上下文条数（服务端返回目标 + 约一半更早 + 约一半更新）。 */
const val MESSAGE_CONTEXT_LIMIT = 40

/** 定位的消息已删除、不存在或在入群前不可见（服务端 404）。 */
class MessageUnavailableException(val messageId: String) : IllegalStateException("message $messageId is unavailable")

/**
 * 置顶列表与“按消息取上下文”的远端读取。结果只返回给调用方，不写本地消息缓存：
 * 上下文窗口与本地连续历史之间可能有缺口，写入缓存会被当成连续历史。
 */
internal class DetachedMessageLoader(
    private val remote: ChatRemoteDataSource,
    private val resolver: IncomingChatMessageResolver,
    private val token: () -> String,
    private val cachedMessages: suspend (String) -> List<ChatMessage>,
) {
    /** 最近置顶在前；null 表示服务端不支持（旧版本 404）。 */
    suspend fun pinned(roomId: String): List<ChatMessage>? {
        val incoming = remote.fetchPinnedMessages(roomId = roomId, token = token()) ?: return null
        val cached = cachedMessages(roomId).associateBy { it.id }
        return incoming.map { resolve(it, cached[it.id]) }.filterNot { it.isDeleted }
    }

    /** 目标消息及上下文，按时间从旧到新；目标不可见时抛 [MessageUnavailableException]。 */
    suspend fun around(roomId: String, messageId: String, limit: Int): List<ChatMessage> {
        val incoming =
            try {
                remote.loadMessagesAround(roomId = roomId, messageId = messageId, token = token(), limit = limit)
            } catch (error: NetworkFailure) {
                if (error.statusCode == 404) throw MessageUnavailableException(messageId)
                throw error
            }
        val resolved = resolveSorted(roomId, incoming)
        // 不认识 around_id 的旧服务端会忽略该参数并返回最新一页：目标不在其中时同样视为无法定位。
        if (resolved.none { it.id == messageId }) throw MessageUnavailableException(messageId)
        return resolved
    }

    /** 上下文窗口内继续向前/向后翻页，按时间从旧到新。 */
    suspend fun page(roomId: String, beforeId: String?, sinceId: String?, limit: Int): List<ChatMessage> =
        resolveSorted(
            roomId,
            remote.loadMessages(roomId = roomId, token = token(), limit = limit, beforeId = beforeId, sinceId = sinceId),
        )

    private suspend fun resolveSorted(roomId: String, incoming: List<BackendChatMessage>): List<ChatMessage> {
        val cached = cachedMessages(roomId).associateBy { it.id }
        return incoming
            .map { resolve(it, cached[it.id]) }
            .distinctBy { it.id }
            .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
    }

    private suspend fun resolve(incoming: BackendChatMessage, cached: ChatMessage?): ChatMessage =
        resolver.resolve(incoming, E2eeMessageSource.History, cached).withAttachmentLocalPathsFrom(cached)
}
