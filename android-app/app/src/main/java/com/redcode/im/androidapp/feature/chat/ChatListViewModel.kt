package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.network.DisplayError
import com.redcode.im.androidapp.network.toDisplayError
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.rooms.InMemoryRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import androidx.annotation.StringRes
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.network.NetworkFailure
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.channels.awaitClose
import kotlinx.coroutines.delay
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.channelFlow
import kotlinx.coroutines.flow.collect
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

import com.redcode.im.androidapp.data.chat.DeleteChatMode
import com.redcode.im.androidapp.data.chat.isEndpointMissing
import com.redcode.im.androidapp.data.chat.isMessageRuntimeConflict

class ChatListViewModel(
    private val chatRepository: ChatRepository,
    private val roomRepository: RoomRepository = InMemoryRoomRepository(),
) : ViewModel() {
    val chats: StateFlow<List<ChatSummary>> =
        chatRepository.chats.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())
    private val _uiChats = MutableStateFlow<List<ChatSummary>>(emptyList())
    val uiChats: StateFlow<List<ChatSummary>> = _uiChats.asStateFlow()
    private val _errorMessage = MutableStateFlow<DisplayError?>(null)
    val errorMessage: StateFlow<DisplayError?> = _errorMessage.asStateFlow()
    private val _archivedChat = MutableStateFlow<ChatSummary?>(null)
    val archivedChat: StateFlow<ChatSummary?> = _archivedChat.asStateFlow()
    private val _groupMembers = MutableStateFlow<Map<String, List<RoomMember>>>(emptyMap())
    val groupMembers: StateFlow<Map<String, List<RoomMember>>> = _groupMembers.asStateFlow()
    private val _groupMemberCounts = MutableStateFlow<Map<String, Int>>(emptyMap())
    val groupMemberCounts: StateFlow<Map<String, Int>> = _groupMemberCounts.asStateFlow()

    // ---------- v4 会话列表（011 T027） ----------

    /** 服务端自定义分组；v3 服务端恒为空，界面只显示内置分组。 */
    val folders: StateFlow<List<ChatFolder>> =
        chatRepository.chatFolders.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())

    /** 是否显示“标为未读”：只有确认是 v3 服务端（没有该接口）时才隐藏。 */
    val markUnreadSupported: StateFlow<Boolean> =
        chatRepository.chatV4ApiSupported
            .map { it != false }
            .stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), true)

    /** 本机已归档的会话（“已归档”入口）。 */
    val archivedChats: StateFlow<List<ChatSummary>> =
        chatRepository.archivedChats.stateIn(viewModelScope, SharingStarted.WhileSubscribed(5_000), emptyList())

    private val _initialLoadDone = MutableStateFlow(false)

    /** 首次拉取会话列表是否已结束（成功或失败）；之前且本地没有缓存时显示加载态。 */
    val initialLoadDone: StateFlow<Boolean> = _initialLoadDone.asStateFlow()

    private val _notice = MutableStateFlow<ChatListNotice?>(null)

    /** 操作结果轻提示（已置顶、已归档…）；界面显示后调用 [consumeNotice]。 */
    val notice: StateFlow<ChatListNotice?> = _notice.asStateFlow()

    init {
        viewModelScope.launch {
            chats
                .quietLatest(3_000)
                .collect { _uiChats.value = it }
        }
        viewModelScope.launch { loadChats() }
        viewModelScope.launch { refreshFoldersQuietly() }
        refreshArchivedChats(refreshInbox = false)
        viewModelScope.launch {
            // 启动后给 WS 与 API 一次追赶窗口，确保列表先稳定展示当前最新摘要。
            delay(5_000)
            refreshNow()
        }
        viewModelScope.launch {
            chats.collect { summaries ->
                summaries
                    .filter { it.roomType == ChatRoomType.Group }
                    .map { it.roomId }
                    .filterNot { _groupMembers.value.containsKey(it) }
                    .forEach { roomId ->
                        viewModelScope.launch {
                            runCatchingCancellable { roomRepository.refreshMembers(roomId) }
                                .onSuccess { members ->
                                    _groupMembers.update { it + (roomId to members) }
                                }
                        }
                    }
            }
        }
        viewModelScope.launch {
            roomRepository.rooms.collect { rooms ->
                _groupMemberCounts.value =
                    rooms
                        .filter { it.roomType == "group" }
                        .mapNotNull { room -> room.memberCount?.let { it to room.id } }
                        .associate { (count, roomId) -> roomId to count }
            }
        }
    }

    private suspend fun loadChats() {
        try {
            chatRepository.refreshChats()
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            _errorMessage.value = error.toDisplayError(AppText.string(R.string.g1_load_chats_failed))
            _initialLoadDone.value = true
            return
        }
        try {
            chatRepository.refreshUnreadCounts()
            _errorMessage.value = null
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            _errorMessage.value = error.toDisplayError(AppText.string(R.string.g1_load_unread_failed))
        }
        _initialLoadDone.value = true
        refreshNow()
    }

    /** 错误态“重试”：重新拉取会话列表与分组。 */
    fun retryLoad() {
        _errorMessage.value = null
        _initialLoadDone.value = false
        viewModelScope.launch { loadChats() }
        refreshFolders()
    }

    /** 分组拉取失败不打扰用户：保留上一次的分组，下次进入列表再试。 */
    private suspend fun refreshFoldersQuietly() {
        try {
            chatRepository.refreshChatFolders()
        } catch (error: CancellationException) {
            throw error
        } catch (_: Exception) {
        }
    }

    fun refreshFolders() {
        viewModelScope.launch { refreshFoldersQuietly() }
    }

    fun consumeNotice() {
        _notice.value = null
    }

    private fun notify(@StringRes messageRes: Int) {
        _notice.value = ChatListNotice(messageRes)
    }

    /** 进入聊天列表/返回聊天列表时立即展示当前最新摘要，避免等待安静窗口。 */
    fun refreshNow() {
        _uiChats.value = chats.value
    }

    /** 列表操作统一入口：成功后立即刷新列表并提示，失败给出错误（不崩溃）。 */
    private fun runListAction(
        @StringRes successRes: Int?,
        failureFallback: String,
        action: suspend () -> Unit,
    ) {
        viewModelScope.launch {
            try {
                action()
                _errorMessage.value = null
                // 操作结果应立即可见，不等 3 秒安静窗口；本地库写入经由 Flow 回流需要一拍。
                refreshSoon()
                successRes?.let(::notify)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (error is NetworkFailure && error.isMissingRoute()) {
                    notify(R.string.v4_chat_server_unsupported)
                } else {
                    _errorMessage.value = error.toDisplayError(failureFallback)
                }
            }
        }
    }

    private suspend fun refreshSoon() {
        refreshNow()
        delay(120)
        refreshNow()
    }

    /** 置顶 / 取消置顶（v4 入口带提示）。 */
    fun setPinnedWithNotice(chat: ChatSummary, pinned: Boolean) =
        runListAction(
            successRes = if (pinned) R.string.v4_chat_toast_pinned else R.string.v4_chat_toast_unpinned,
            failureFallback = AppText.string(R.string.g1_update_chat_pin_failed),
        ) { chatRepository.setChatPinned(roomId = chat.roomId, pinned = pinned) }

    /** 静音 / 取消静音（v4 入口带提示）。 */
    fun setMutedWithNotice(chat: ChatSummary, muted: Boolean) =
        runListAction(
            successRes = if (muted) R.string.v4_chat_toast_muted else R.string.v4_chat_toast_unmuted,
            failureFallback = AppText.string(R.string.g1_update_mute_failed),
        ) { chatRepository.setChatMuted(roomId = chat.roomId, muted = muted) }

    /** 标为未读（011 FR-028）；v3 服务端没有该接口时提示“服务器暂不支持”，入口随后隐藏。 */
    fun markChatUnread(chat: ChatSummary) =
        runListAction(
            successRes = R.string.v4_chat_toast_marked_unread,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) { chatRepository.setChatMarkedUnread(roomId = chat.roomId, marked = true) }

    /** 标为已读：上报到最后一条消息，服务端同时清除“标为未读”。 */
    fun markChatRead(chat: ChatSummary) =
        runListAction(
            successRes = R.string.v4_chat_toast_marked_read,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) { chatRepository.markChatRead(chat.roomId) }

    /** 011 T052：已归档会话标为已读；已归档列表来自服务端，操作后重读以刷新未读标记。 */
    fun markArchivedChatRead(chat: ChatSummary) =
        runListAction(
            successRes = R.string.v4_chat_toast_marked_read,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) {
            chatRepository.markChatRead(chat.roomId)
            chatRepository.refreshArchivedChats()
        }

    /** 011 T052：已归档会话标为未读。 */
    fun markArchivedChatUnread(chat: ChatSummary) =
        runListAction(
            successRes = R.string.v4_chat_toast_marked_unread,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) {
            chatRepository.setChatMarkedUnread(roomId = chat.roomId, marked = true)
            chatRepository.refreshArchivedChats()
        }

    /** 多个会话标为已读（编辑模式）。 */
    fun markChatsRead(chats: List<ChatSummary>) =
        runListAction(
            successRes = R.string.v4_chat_toast_marked_read,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) { chats.forEach { chatRepository.markChatRead(it.roomId) } }

    /** 全部已读（`POST /rooms/read-all`；v3 服务端退回逐个会话上报）。 */
    fun markAllRead() =
        runListAction(
            successRes = R.string.v4_chat_toast_all_read,
            failureFallback = AppText.string(R.string.g1_update_read_state_failed),
        ) { chatRepository.markAllChatsRead() }

    /** 归档（v4 入口）：会话进入“已归档”。 */
    fun archiveChats(chats: List<ChatSummary>) =
        runListAction(
            successRes = R.string.v4_chat_toast_archived,
            failureFallback = AppText.string(R.string.g1_archive_chat_failed),
        ) { chats.forEach { chatRepository.setChatArchived(roomId = it.roomId, archived = true) } }

    fun unarchiveChat(chat: ChatSummary) =
        runListAction(
            successRes = R.string.v4_chat_toast_unarchived,
            failureFallback = AppText.string(R.string.g1_restore_chat_failed),
        ) { chatRepository.setChatArchived(roomId = chat.roomId, archived = false) }

    /**
     * 019 FR-003 删除聊天：清掉自己这边的历史并从列表移除（新消息到达时以空历史重新出现）。
     * 私聊 [forPeer] 为真时同时为对方删除；群聊 [leaveGroups] 为真时退出并删除，否则只删自己这边。
     * relay_only 下服务端不能删除：退群走退群接口，其余只删本地。
     */
    fun deleteChats(chats: List<ChatSummary>, leaveGroups: Boolean, forPeer: Boolean = false) =
        runListAction(
            successRes = R.string.v4_chat_toast_deleted,
            failureFallback = AppText.string(R.string.v4_chat_delete_failed),
        ) {
            chats.filter { it.roomType != ChatRoomType.Favorite }.forEach { chat ->
                val mode =
                    when {
                        chat.roomType == ChatRoomType.Group && leaveGroups -> DeleteChatMode.LeaveGroup
                        chat.roomType == ChatRoomType.Direct && forPeer -> DeleteChatMode.ForBoth
                        else -> DeleteChatMode.OnlyMe
                    }
                try {
                    chatRepository.deleteChat(chat.roomId, mode)
                } catch (error: Exception) {
                    if (error is CancellationException) throw error
                    if (mode == DeleteChatMode.LeaveGroup && (error.isMessageRuntimeConflict() || error.isEndpointMissing())) {
                        roomRepository.leaveRoom(chat.roomId)
                        // 退群后服务端会话列表不再包含该群：重新拉取列表即从本机移除。
                        chatRepository.refreshChats()
                    } else {
                        throw error
                    }
                }
            }
        }

    /** 019：进入“已归档”或刷新列表时从服务端拉取已归档会话（跨设备一致）；失败保留本机记录。 */
    fun refreshArchivedChats(refreshInbox: Boolean = true) {
        viewModelScope.launch {
            try {
                chatRepository.refreshArchivedChats()
                // 在其它设备取消归档的会话已不在已归档列表：同步重读会话列表，让它回到收件箱（启动时 loadChats 已在刷，跳过重复请求）。
                if (refreshInbox) chatRepository.refreshChats()
            } catch (error: CancellationException) {
                throw error
            } catch (_: Exception) {
            }
        }
    }

    fun togglePinned(chat: ChatSummary) {
        setChatPinned(chat = chat, pinned = !chat.isPinned)
    }

    fun setChatPinned(chat: ChatSummary, pinned: Boolean) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setChatPinned(roomId = chat.roomId, pinned = pinned)
                _errorMessage.value = null
            }.onFailure { error ->
                _errorMessage.update { error.toDisplayError(AppText.string(R.string.g1_update_chat_pin_failed)) }
            }
        }
    }

    fun toggleMuted(chat: ChatSummary) {
        setChatMuted(chat = chat, muted = !chat.isMuted)
    }

    fun setChatMuted(chat: ChatSummary, muted: Boolean) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setChatMuted(roomId = chat.roomId, muted = muted)
                _errorMessage.value = null
            }.onFailure { error ->
                _errorMessage.update { error.toDisplayError(AppText.string(R.string.g1_update_mute_failed)) }
            }
        }
    }

    fun setNotificationMode(chat: ChatSummary, mode: ChatNotificationMode) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setNotificationMode(roomId = chat.roomId, mode = mode)
                _errorMessage.value = null
            }.onFailure { error ->
                _errorMessage.update { error.toDisplayError(AppText.string(R.string.g1_update_chat_notification_failed)) }
            }
        }
    }

    fun archiveChat(chat: ChatSummary) {
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setChatArchived(roomId = chat.roomId, archived = true)
                _archivedChat.value = chat
                _errorMessage.value = null
            }.onFailure { error ->
                _errorMessage.update { error.toDisplayError(AppText.string(R.string.g1_archive_chat_failed)) }
            }
        }
    }

    fun restoreArchivedChat() {
        val chat = _archivedChat.value ?: return
        viewModelScope.launch {
            runCatchingCancellable {
                chatRepository.setChatArchived(roomId = chat.roomId, archived = false)
                _archivedChat.value = null
                _errorMessage.value = null
            }.onFailure { error ->
                _errorMessage.update { error.toDisplayError(AppText.string(R.string.g1_restore_chat_failed)) }
            }
        }
    }

    fun dismissArchivedChat() {
        _archivedChat.value = null
    }
}

/**
 * 首次拿到非空列表后立即展示；后续更新进入安静窗口（quietMillis）后才刷新，
 * 高频消息持续涌入时 UI 保持稳定，避免会话摘要逐条跳动。
 */
private fun <E> Flow<List<E>>.quietLatest(quietMillis: Long): Flow<List<E>> =
    channelFlow {
        var latest: List<E>? = null
        var timer: Job? = null
        var shownInitial = false
        val upstreamJob =
            launch {
                collect { value ->
                    if (!shownInitial && value.isNotEmpty()) {
                        shownInitial = true
                        send(value)
                    } else if (shownInitial) {
                        latest = value
                        timer?.cancel()
                        timer =
                            launch {
                                delay(quietMillis)
                                val pending = latest ?: return@launch
                                latest = null
                                send(pending)
                            }
                    }
                }
            }
        awaitClose {
            upstreamJob.cancel()
            timer?.cancel()
        }
    }

/** 会话列表操作后的轻提示；每次操作新建实例，相同文案也能再次触发。 */
class ChatListNotice(@param:StringRes val messageRes: Int)
