package com.redcode.im.androidapp.realtime

import com.redcode.im.androidapp.data.chat.ChatRepository
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.withTimeout

/** Scoped to one signed-in account by the caller. Initial loading remains owned by the screens. */
internal suspend fun recoverChatOnReconnect(
    statuses: Flow<WebSocketConnectionStatus>,
    repository: ChatRepository,
    activeRoomId: () -> String?,
) {
    var authenticatedBefore = false
    statuses.distinctUntilChanged().collectLatest { status ->
        if (status != WebSocketConnectionStatus.Authenticated) return@collectLatest
        repository.onRealtimeAuthenticated()
        if (!authenticatedBefore) {
            authenticatedBefore = true
            return@collectLatest
        }
        suspend fun recover(block: suspend () -> Unit) {
            try {
                withTimeout(30_000) { block() }
            } catch (_: TimeoutCancellationException) {
                currentCoroutineContext().ensureActive()
            } catch (cancelled: CancellationException) {
                throw cancelled
            } catch (_: Exception) {
                // One failed endpoint must not prevent recovery of the active conversation.
            }
            currentCoroutineContext().ensureActive()
        }
        activeRoomId()?.let { roomId ->
            recover { repository.refreshUnreadCount(roomId) }
            recover { repository.recoverRecentMessages(roomId) }
        }
        recover { repository.refreshChats() }
        recover { repository.refreshUnreadCounts() }
        // 011 T052（W7）：分组变化只推给在线连接，断线期间在其它设备改的分组要在重连后补拉（对齐 iOS）。
        recover { repository.refreshChatFolders() }
    }
}
