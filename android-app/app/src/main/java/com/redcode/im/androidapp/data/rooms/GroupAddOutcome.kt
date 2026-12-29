package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AddMembersResult
import com.redcode.im.androidapp.ui.i18n.AppText

/**
 * 019 FR-034：建群 / 加成员按对方“谁可以拉我进群”与黑名单的处理结果。
 * 被拒的人取 `rejected_user_ids` 与 `rejected[].user_id` 的并集；同一人不重复计数。
 */
data class GroupAddOutcome(
    val addedUserIds: List<String> = emptyList(),
    val skippedUserIds: List<String> = emptyList(),
    val invitedUserIds: List<String> = emptyList(),
    val rejectedUserIds: List<String> = emptyList(),
    val readdedUserIds: List<String> = emptyList(),
) {
    val invitedCount: Int get() = invitedUserIds.size
    val rejectedCount: Int get() = rejectedUserIds.size
    val readdedCount: Int get() = readdedUserIds.size

    /** 是否需要额外提示（有人改发邀请、被拒或曾被移出后重新加入）。 */
    val needsNotice: Boolean get() = invitedCount > 0 || rejectedCount > 0 || readdedCount > 0

    /** 提示文案：“已向 N 人发送邀请”“N 人无法添加”“其中 N 人曾被移出”，可同时出现；都没有时为空列表。 */
    fun noticeLines(): List<String> =
        buildList {
            if (invitedCount > 0) add(AppText.string(R.string.v4_019s_group_invited, invitedCount))
            if (rejectedCount > 0) add(AppText.string(R.string.v4_019s_group_rejected, rejectedCount))
            if (readdedCount > 0) add(AppText.string(R.string.v4_019s_group_readded, readdedCount))
        }

    companion object {
        fun of(
            added: List<String>,
            skipped: List<String>,
            invited: List<String>,
            rejectedIds: List<String>,
            rejected: List<BackendRejectedMember>,
            readded: List<String> = emptyList(),
        ): GroupAddOutcome {
            fun clean(ids: List<String>) = ids.map(String::trim).filter(String::isNotEmpty).distinct()
            val rejectedAll = clean(rejectedIds + rejected.map { it.userId })
            return GroupAddOutcome(
                addedUserIds = clean(added),
                skippedUserIds = clean(skipped),
                invitedUserIds = clean(invited) - rejectedAll.toSet(),
                rejectedUserIds = rejectedAll,
                readdedUserIds = clean(readded),
            )
        }

        fun from(result: AddMembersResult): GroupAddOutcome =
            GroupAddOutcome(result.addedUserIds, result.skippedUserIds, result.invitedUserIds, result.rejectedUserIds, result.readdedUserIds)
    }
}

/** 建群结果的暂存（按 room_id，取一次即删）；仓库接口只返回 RoomInfo，界面经此读取邀请 / 被拒人数。 */
object GroupCreateOutcomes {
    private val outcomes = LinkedHashMap<String, GroupAddOutcome>()

    @Synchronized
    fun record(roomId: String, outcome: GroupAddOutcome) {
        outcomes[roomId] = outcome
        while (outcomes.size > 16) outcomes.remove(outcomes.keys.first())
    }

    @Synchronized
    fun take(roomId: String): GroupAddOutcome? = outcomes.remove(roomId)
}
