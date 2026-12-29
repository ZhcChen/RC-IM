package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.lifecycle.ViewModel
import androidx.lifecycle.viewModelScope
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.rooms.GroupMemberLabel
import com.redcode.im.androidapp.feature.rooms.groupMemberLabel
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

enum class MessageReadsTab {
    Read,
    Unread,
}

data class MessageReadsUiState(
    val readUsers: List<MessageReadInfo> = emptyList(),
    val members: List<RoomMember> = emptyList(),
    val tab: MessageReadsTab = MessageReadsTab.Read,
    val isLoading: Boolean = false,
    val errorMessage: String? = null,
    /** 发送者本人（不计入未读）。放在构造参数里：数据类 copy 不会带上类体里的属性，加载后曾被重置为空。 */
    val senderId: String = "",
) {
    val readUserIds: Set<String>
        get() = readUsers.map { it.userId }.toSet()

    val unreadMembers: List<RoomMember>
        get() =
            members.filter { member ->
                member.userId != senderId && member.userId !in readUserIds
            }
}

class MessageReadsViewModel(
    private val chatRepository: ChatRepository,
    private val roomRepository: RoomRepository,
    private val roomId: String,
    private val messageId: String,
    private val senderId: String,
) : ViewModel() {
    private val _uiState = MutableStateFlow(MessageReadsUiState(senderId = senderId))
    val uiState: StateFlow<MessageReadsUiState> = _uiState.asStateFlow()

    init {
        refresh()
    }

    fun setTab(tab: MessageReadsTab) {
        _uiState.update { it.copy(tab = tab) }
    }

    fun refresh() {
        viewModelScope.launch {
            _uiState.update { it.copy(isLoading = true, errorMessage = null) }
            runCatchingCancellable {
                val reads = chatRepository.fetchMessageReads(roomId, messageId)
                val members = roomRepository.refreshMembers(roomId)
                reads to members
            }.onSuccess { (reads, members) ->
                _uiState.update {
                    it.copy(readUsers = reads, members = members, isLoading = false, errorMessage = null)
                }
            }.onFailure { error ->
                _uiState.update { it.copy(isLoading = false, errorMessage = localizeServerError(error) ?: AppText.string(R.string.g1_read_status_load_failed)) }
            }
        }
    }
}

/** 已读名单一行的显示名：与群成员列表同一规则（备注 > 昵称 > 账号，第二行区分同名）。 */
internal fun messageReaderLabel(reader: MessageReadInfo, remark: String?): GroupMemberLabel =
    groupMemberLabel(
        RoomMember(userId = reader.userId, username = reader.username, nickname = reader.nickname),
        remark,
    )
