package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.MessageSystemEvent

/**
 * 服务端在好友通过后自动写入的固定中文系统消息：`你与 {昵称或用户名} 已成为好友，开始聊天吧！`
 * （api/src/handlers/friend.rs）。历史消息已按中文存库，所以客户端按固定格式识别后映射为本地化模板。
 */
private val friendAcceptedNotice = Regex("^你与 (.+) 已成为好友，开始聊天吧！$", RegexOption.DOT_MATCHES_ALL)

/** 命中好友通过系统消息时返回对方昵称，否则 null。 */
fun friendAcceptedNoticeName(raw: String?): String? =
    raw?.trim()?.let { friendAcceptedNotice.find(it)?.groupValues?.get(1) }

fun isFriendAcceptedNotice(raw: String?): Boolean = friendAcceptedNoticeName(raw) != null

/** 群公告变更系统消息在部件 extra 中的 `system_event` 取值。 */
const val GROUP_ANNOUNCEMENT_SYSTEM_EVENT = "group_announcement"

enum class GroupAnnouncementAction(val wireValue: String) {
    Updated("updated"),
    Deleted("deleted"),
}

data class GroupAnnouncementNotice(
    val action: GroupAnnouncementAction,
    val actorName: String,
)

/**
 * 群管理员发布/修改/删除群公告时服务端写入的西语固定句式：
 * `{显示名} actualizó el anuncio del grupo` / `{显示名} eliminó el anuncio del grupo`。
 */
private val groupAnnouncementUpdatedNotice = Regex("^(.+) actualizó el anuncio del grupo$", RegexOption.DOT_MATCHES_ALL)
private val groupAnnouncementDeletedNotice = Regex("^(.+) eliminó el anuncio del grupo$", RegexOption.DOT_MATCHES_ALL)

/**
 * 识别群公告变更系统消息。优先读 extra：`system_event=group_announcement` 时 action 只认 updated/deleted，
 * 未知 action 或正文里取不到显示名时返回 null（调用方原样显示正文）；extra 是其它系统事件时也返回 null。
 * 没有 extra（会话列表摘要、旧缓存）时按两种西语句式回退匹配。
 */
fun groupAnnouncementNotice(raw: String?, systemEvent: MessageSystemEvent? = null): GroupAnnouncementNotice? {
    val text = raw?.trim() ?: return null
    val updatedName = groupAnnouncementUpdatedNotice.find(text)?.groupValues?.get(1)?.trim()?.takeIf(String::isNotEmpty)
    val deletedName = groupAnnouncementDeletedNotice.find(text)?.groupValues?.get(1)?.trim()?.takeIf(String::isNotEmpty)
    if (systemEvent != null) {
        if (systemEvent.event != GROUP_ANNOUNCEMENT_SYSTEM_EVENT) return null
        val action = GroupAnnouncementAction.entries.firstOrNull { it.wireValue == systemEvent.action } ?: return null
        val name = updatedName ?: deletedName ?: return null
        return GroupAnnouncementNotice(action, name)
    }
    updatedName?.let { return GroupAnnouncementNotice(GroupAnnouncementAction.Updated, it) }
    deletedName?.let { return GroupAnnouncementNotice(GroupAnnouncementAction.Deleted, it) }
    return null
}

/**
 * 命中则返回当前界面语言的文案，未命中原样返回（含 null）。
 * [matchAnnouncementSentence]=false（明确不是 system 的普通消息）时，没有 extra 就不按群公告句式猜测。
 */
fun localizeSystemMessage(
    raw: String?,
    systemEvent: MessageSystemEvent? = null,
    matchAnnouncementSentence: Boolean = true,
): String? {
    friendAcceptedNoticeName(raw)?.let { return AppText.string(R.string.system_msg_friend_accepted, it) }
    if (systemEvent == null && !matchAnnouncementSentence) return raw
    val notice = groupAnnouncementNotice(raw, systemEvent) ?: return raw
    return when (notice.action) {
        GroupAnnouncementAction.Updated -> AppText.string(R.string.system_msg_group_announcement_updated, notice.actorName)
        GroupAnnouncementAction.Deleted -> AppText.string(R.string.system_msg_group_announcement_deleted, notice.actorName)
    }
}
