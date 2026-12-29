package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.RoomMember
import java.util.Locale

/** 群聊 @成员候选：[token] 是插入正文的、一定能被服务端识别的那段（账号，账号不可用时才退回单词昵称）。 */
data class MentionCandidate(val member: RoomMember, val token: String) {
    val userId: String get() = member.userId
    val displayName: String get() = member.displayName
}

/**
 * 群聊「@成员」。切分与匹配规则对齐服务端 api/src/services/push.rs：
 * - `@` 后的 token 只含 ASCII 字母数字、`_`、`-` 与非 ASCII 字母数字，遇到空格 / 标点即结束；
 * - 服务端把 token 小写后与成员的 username 或 nickname 整体比较，所以插入的必须是完整 token：
 *   昵称里有空格或标点就识别不了，因此插入账号（username）；账号为空（群成员资料受限）或含 token 以外字符
 *   （如被脱敏的手机号）时才退回「本身就是单个 token 的昵称」，两者都不行的成员不出现在候选里。
 * 成员数据直接用聊天页进入时已经刷新的群成员列表，选择候选不再额外请求；候选数量限制在 [MAX_CANDIDATES]。
 */
object MentionMembers {
    const val MAX_CANDIDATES = 30

    /** 服务端 normalize_mention_token：去空白、去首尾 `@`、转小写。 */
    fun normalize(raw: String): String = raw.trim().trim('@').lowercase(Locale.ROOT)

    /** 整段都是服务端能完整切出的 token 字符（且非空）。 */
    fun isMentionToken(value: String): Boolean {
        if (value.isEmpty()) return false
        var i = 0
        while (i < value.length) {
            val cp = value.codePointAt(i)
            if (!MentionAll.isTokenCodePoint(cp)) return false
            i += Character.charCount(cp)
        }
        return true
    }

    /** 成员可被稳定 @ 的 token；没有则为 null。 */
    fun tokenOf(member: RoomMember): String? {
        val username = member.username.trim()
        if (isMentionToken(username)) return username
        val nickname = member.nickname?.trim().orEmpty()
        if (isMentionToken(nickname)) return nickname
        return null
    }

    /** 输入框里光标处正在输入的 `@xxx`：[range] 为 `@xxx` 的区间（开始含、结束含），[query] 为 `@` 之后的文字。 */
    data class Query(val range: IntRange, val query: String)

    fun queryAt(text: String, cursor: Int): Query? {
        val range = MentionAll.suggestionRange(text, cursor) ?: return null
        return Query(range, text.substring(range.first + 1, range.last + 1))
    }

    /**
     * 候选成员：仅群聊；排除本人；按昵称 / 账号 / 显示名模糊（不分大小写）筛选，前缀命中优先，其余保持成员列表顺序。
     * 私聊、收藏夹等非群聊一律返回空。
     */
    fun candidates(
        roomType: ChatRoomType,
        members: List<RoomMember>,
        selfUserId: String,
        query: String,
        limit: Int = MAX_CANDIDATES,
    ): List<MentionCandidate> {
        if (roomType != ChatRoomType.Group) return emptyList()
        val q = query.trim().lowercase(Locale.ROOT)
        val prefix = ArrayList<MentionCandidate>()
        val contains = ArrayList<MentionCandidate>()
        for (member in members) {
            if (member.userId == selfUserId) continue
            val token = tokenOf(member) ?: continue
            val candidate = MentionCandidate(member, token)
            if (q.isEmpty()) {
                prefix += candidate
                if (prefix.size >= limit) break
                continue
            }
            val fields = listOf(member.username, member.nickname.orEmpty(), member.displayName).map { it.lowercase(Locale.ROOT) }
            when {
                fields.any { it.startsWith(q) } -> prefix += candidate
                fields.any { it.contains(q) } -> contains += candidate
            }
        }
        return (prefix + contains).take(limit)
    }

    /** 选中候选后插入的文字：`@用户名 `（末尾带空格，保证后续输入不会并进 token）。 */
    fun insertionText(candidate: MentionCandidate): String = "@${candidate.token} "

    data class Insertion(val text: String, val cursor: Int)

    /** 把 [range]（`@xxx`）替换为候选的插入文字，返回新正文与光标位置。 */
    fun insert(text: String, range: IntRange, candidate: MentionCandidate): Insertion {
        val inserted = insertionText(candidate)
        val next = text.substring(0, range.first) + inserted + text.substring(range.last + 1)
        return Insertion(next, range.first + inserted.length)
    }

    /** 正文里一段可点击的 @名字：[range] 为 `@名字` 区间（含 `@`，闭区间），[userId] 为对应的被 @ 成员。 */
    data class MentionSpan(val range: IntRange, val userId: String)

    /**
     * 024 FR-009：把正文里的 `@名字` 对应到被 @ 的群成员。
     * 只在 [mentionedUserIds]（服务端落库的被 @ 成员）里找，按账号或昵称匹配（不区分大小写，与服务端口径一致）；
     * 受限成员账号为空，只按昵称。@所有人、对应不到成员（已退群 / 不在被 @ 名单）、同名多人无法确定时不生成区间（无动作）。
     */
    fun resolveSpans(text: String, mentionedUserIds: List<String>, members: List<RoomMember>): List<MentionSpan> {
        if (mentionedUserIds.isEmpty() || !text.contains('@')) return emptyList()
        val candidates = members.filter { it.userId in mentionedUserIds }
        if (candidates.isEmpty()) return emptyList()
        return MentionAll.tokenRanges(text).mapNotNull { range ->
            val token = normalize(text.substring(range.first + 1, range.last + 1))
            if (token.isEmpty() || MentionAll.isMentionAllToken(token)) return@mapNotNull null
            val matched =
                candidates
                    .filter { member ->
                        normalize(member.username).takeIf { it.isNotEmpty() } == token ||
                            normalize(member.nickname.orEmpty()).takeIf { it.isNotEmpty() } == token
                    }.map { it.userId }.distinct()
            matched.singleOrNull()?.let { MentionSpan(range, it) }
        }
    }

    /**
     * 本人可被 @ 到的 token（小写）：账号与昵称（服务端只按成员的 username / nickname 匹配），
     * 只保留服务端能完整识别的单个 token。成员列表里没有本人时不高亮 @个人，只高亮 @所有人。
     * 用于把收到的消息里「@到自己」的片段高亮。
     */
    fun selfTokens(members: List<RoomMember>, selfUserId: String): Set<String> {
        val me = members.firstOrNull { it.userId == selfUserId }
        return listOfNotNull(me?.username, me?.nickname)
            .map(::normalize)
            .filter(::isMentionToken)
            .toSet()
    }
}
