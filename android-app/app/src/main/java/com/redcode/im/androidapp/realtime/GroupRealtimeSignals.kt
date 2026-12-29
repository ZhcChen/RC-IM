package com.redcode.im.androidapp.realtime

import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.asSharedFlow

/**
 * 群事件对打开中页面的通知（011 T044 / T045）。成员、群主、群设置等数据由 [RealtimeEventProcessor] 先写入
 * 房间仓储（会话页与群资料页订阅仓储 Flow，自动更新）；仓储外的页面状态（公告、管理员 / 禁言列表、
 * “已被移出群聊”）靠这里的信号重读。
 */
data class GroupRealtimeSignal(val roomId: String, val kind: Kind) {
    enum class Kind {
        /** 本人被移出 / 退出群（`group_member_changed` 的 kicked / left 指向自己）：群已出列表，会话进入不可发送态。 */
        RemovedSelf,

        /** 其他成员变化（入群、移出、角色、禁言）：成员已重读。 */
        Members,

        /** 群主转让：群资料与成员角色已重读。 */
        OwnerTransferred,

        /** 群设置（全员禁言、成员权限开关等）已重读。 */
        Settings,

        /** 群公告更新：页面自行重读公告。 */
        Announcement,
    }
}

object GroupRealtimeSignals {
    private val signals =
        MutableSharedFlow<GroupRealtimeSignal>(extraBufferCapacity = 64, onBufferOverflow = BufferOverflow.DROP_OLDEST)

    val events: SharedFlow<GroupRealtimeSignal> = signals.asSharedFlow()

    fun emit(signal: GroupRealtimeSignal) {
        signals.tryEmit(signal)
    }
}

/**
 * 011 T052（W5）：好友关系被删除（WS `friendship_deleted`，携带对方 user_id）。打开中的私聊收到后重读
 * peer-events，让“对方已删除你”的提示与输入锁定实时出现，不必退出重进。
 */
object PeerRealtimeSignals {
    private val signals =
        MutableSharedFlow<String>(extraBufferCapacity = 16, onBufferOverflow = BufferOverflow.DROP_OLDEST)

    val friendshipDeleted: SharedFlow<String> = signals.asSharedFlow()

    fun emitFriendshipDeleted(peerUserId: String) {
        signals.tryEmit(peerUserId)
    }
}
