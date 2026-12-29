package com.redcode.im.androidapp.data.roommedia

import com.redcode.im.androidapp.core.model.ChatMessage

/**
 * 单个分段的列表状态（游标分页）。[localOnly] 为 true 表示服务端不可用（E2EE / relay_only），内容来自本设备已下载的消息。
 */
data class RoomMediaListState(
    val items: List<RoomMediaItem> = emptyList(),
    val nextCursor: String? = null,
    val hasMore: Boolean = false,
    val loaded: Boolean = false,
    val localOnly: Boolean = false,
) {
    /** 下一页请求用的游标；已到末页或本地模式时为 null（不再请求）。 */
    val cursorForNextPage: String?
        get() = nextCursor.takeIf { loaded && hasMore && !localOnly }

    /**
     * 合并一页结果：首页（[isFirstPage]）替换，之后追加并按 [RoomMediaItem.stableKey] 去重；
     * 服务端 `available=false` 时改用 [localMessages] 生成全部本地项，不再翻页。
     */
    fun merge(page: RoomMediaPage, isFirstPage: Boolean, localMessages: () -> List<ChatMessage>): RoomMediaListState {
        if (!page.available) {
            return RoomMediaListState(
                items = RoomMediaLocal.items(localMessages(), page.kind),
                nextCursor = null,
                hasMore = false,
                loaded = true,
                localOnly = true,
            )
        }
        val merged = if (isFirstPage) page.items else (items + page.items).distinctBy { it.stableKey }
        return RoomMediaListState(items = merged, nextCursor = page.nextCursor, hasMore = page.hasMore, loaded = true, localOnly = false)
    }
}
