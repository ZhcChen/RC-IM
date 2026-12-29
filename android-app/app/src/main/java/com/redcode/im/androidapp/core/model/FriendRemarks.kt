package com.redcode.im.androidapp.core.model

import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * 当前登录用户给好友设的备注（userId -> 备注）的进程内镜像，供聊天里显示发送者名字（V23-30）。
 *
 * 由 [com.redcode.im.androidapp.di.AppContainer] 订阅联系人仓库的 `contacts` 流写入：
 * 好友列表刷新、改备注、删好友（含实时事件 `friendship_deleted` 触发的重读）、退出登录清空本地联系人，
 * 都会经由该流反映到这里；界面通过 [flow] 订阅后自动刷新。
 */
object FriendRemarks {
    private val state = MutableStateFlow<Map<String, String>>(emptyMap())

    val flow: StateFlow<Map<String, String>> = state.asStateFlow()

    val current: Map<String, String>
        get() = state.value

    fun update(remarks: Map<String, String>) {
        state.value = remarks
    }

    fun clear() {
        state.value = emptyMap()
    }
}

/** 好友备注映射（userId -> 去首尾空格的非空备注）。 */
fun List<Contact>.friendRemarkMap(): Map<String, String> =
    mapNotNull { contact ->
        contact.remark?.trim()?.takeIf { it.isNotEmpty() && contact.userId.isNotBlank() }?.let { contact.userId to it }
    }.toMap()

/**
 * 聊天里的发送者显示名：我的好友备注 > [senderName]。
 *
 * [senderName] 是 DTO 解析时按 昵称 > 账号 生成的名字（「群成员资料仅群主/管理员可见」开启时为
 * 昵称 > userId 前 8 位，不回落账号，见 [memberFallbackDisplayName]），这里只在其上叠加备注。
 */
fun friendAwareSenderName(
    senderId: String?,
    senderName: String,
    remarks: Map<String, String> = FriendRemarks.current,
): String {
    val remark = senderId?.takeIf { it.isNotBlank() }?.let { remarks[it] }?.trim()
    return remark?.takeIf { it.isNotEmpty() } ?: senderName
}
