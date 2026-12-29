package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.feature.chat.GlobalSearchUiState

/**
 * 全局搜索分段（011 T047，原型 `ui-v4/mobile/pages/chatlist.js` `SEGS` / `gsBody`，对齐 macOS T100）：
 * 聊天（本机会话，按名称 / 备注）→ 联系人（好友与群成员按备注 / 昵称 / 账号，另起一节 `GET /users/search` 的 @用户名结果）
 * → 消息（服务端全局消息搜索）。本机分段随输入即时出现，服务端分段 300ms 防抖后出现。
 */
enum class V4GlobalSearchSegment { Chats, Contacts, Messages }

/** 防抖时长（与 macOS `GlobalSearchModel.debounceNanoseconds` 一致）。 */
const val V4_GLOBAL_SEARCH_DEBOUNCE_MILLIS = 300L

/** 群成员段最多显示的人数（macOS 同为 20）。 */
const val V4_GLOBAL_SEARCH_MEMBER_LIMIT = 20

/** 发 `/users/search` 的最短关键词长度（去掉 `@` 后）。 */
const val V4_GLOBAL_SEARCH_USER_MIN_LENGTH = 2

/** 本机搜索所需的数据（由外壳在搜索时读取当前值）。 */
data class GlobalSearchLocalData(
    val currentUserId: String = "",
    val chats: List<ChatSummary> = emptyList(),
    val friends: List<Contact> = emptyList(),
    /** roomId → 已加载的群成员。 */
    val groupMembers: Map<String, List<RoomMember>> = emptyMap(),
    /** userId → 我给对方的备注。 */
    val remarks: Map<String, String> = emptyMap(),
    /** 收藏夹会话显示名（本地化）。 */
    val savedTitle: String = "",
    /** 群成员资料仅群主 / 管理员可见时，不在搜索里列出群成员。 */
    val memberProfilesRestricted: Boolean = false,
)

/** 联系人段的一行。 */
data class GlobalSearchPerson(
    val contact: Contact,
    val kind: Kind,
    /** 群成员所在群名（[Kind.GroupMember]）。 */
    val groupName: String? = null,
) {
    enum class Kind { Friend, GroupMember, Username }
}

/** 关键词归一：去首尾空白。 */
fun v4GlobalSearchKeyword(query: String): String = query.trim()

/** 人名类匹配用的关键词：去掉开头的 `@`（“@用户名”）。 */
fun v4GlobalSearchPeopleKeyword(query: String): String = query.trim().removePrefix("@").trim()

/** 折叠大小写与重音后包含（[v4SearchFold]，原型 `has`）。 */
private fun matches(keyword: String, vararg fields: String?): Boolean {
    if (keyword.isEmpty()) return false
    val folded = v4SearchFold(keyword)
    return fields.any { !it.isNullOrBlank() && v4SearchFold(it).contains(folded) }
}

/** 聊天段：会话名、私聊备注命中；收藏夹按本地化名称。 */
fun v4GlobalSearchChats(query: String, data: GlobalSearchLocalData): List<ChatSummary> {
    val keyword = v4GlobalSearchKeyword(query)
    if (keyword.isEmpty()) return emptyList()
    return data.chats.filter { chat ->
        when (chat.roomType) {
            ChatRoomType.Favorite -> matches(keyword, data.savedTitle, chat.title)
            ChatRoomType.Direct -> matches(keyword, chat.title, chat.friendUserId?.let { data.remarks[it] })
            ChatRoomType.Group -> matches(keyword, chat.title)
        }
    }
}

/**
 * 联系人段（本机部分）：好友按备注 / 昵称 / 账号（`@` 可选）；群成员只按昵称 / 备注（不按账号，避免暴露同群成员账号），
 * 最多 [V4_GLOBAL_SEARCH_MEMBER_LIMIT] 人。排除自己、已注销账号，按用户去重（好友优先）。
 */
fun v4GlobalSearchPeople(query: String, data: GlobalSearchLocalData): List<GlobalSearchPerson> {
    val keyword = v4GlobalSearchPeopleKeyword(query)
    if (keyword.isEmpty()) return emptyList()
    val seen = HashSet<String>()
    val friends =
        data.friends
            .filter { it.userId != data.currentUserId && !it.accountDeleted }
            .filter { matches(keyword, it.displayName, it.remark, it.nickname, it.accountName) }
            .filter { seen.add(it.userId) }
            .map { GlobalSearchPerson(it, GlobalSearchPerson.Kind.Friend) }
    if (data.memberProfilesRestricted) return friends
    val groupNames = data.chats.filter { it.roomType == ChatRoomType.Group }.associate { it.roomId to it.title }
    val members =
        data.groupMembers.entries
            .flatMap { (roomId, list) -> list.map { roomId to it } }
            .filter { (_, member) -> member.userId != data.currentUserId && member.userId.isNotBlank() }
            .filter { (_, member) -> matches(keyword, member.nickname, data.remarks[member.userId]) }
            .filter { (_, member) -> seen.add(member.userId) }
            .take(V4_GLOBAL_SEARCH_MEMBER_LIMIT)
            .map { (roomId, member) ->
                val remark = data.remarks[member.userId]
                GlobalSearchPerson(
                    contact =
                        Contact(
                            userId = member.userId,
                            accountName = "",
                            displayName = remark?.takeIf { it.isNotBlank() } ?: member.nickname?.takeIf { it.isNotBlank() } ?: member.displayName,
                            avatarUrl = member.avatarUrl,
                            avatarObjectKey = member.avatarObjectKey,
                            remark = remark,
                            nickname = member.nickname,
                        ),
                    kind = GlobalSearchPerson.Kind.GroupMember,
                    groupName = groupNames[roomId],
                )
            }
    return friends + members
}

/** 是否需要发 `/users/search`。 */
fun v4GlobalSearchShouldSearchUsers(query: String): Boolean = v4GlobalSearchPeopleKeyword(query).length >= V4_GLOBAL_SEARCH_USER_MIN_LENGTH

/** @用户名段：服务端结果去掉自己、已注销与联系人段已列出的人。 */
fun v4GlobalSearchUsernames(results: List<Contact>, people: List<GlobalSearchPerson>, currentUserId: String): List<GlobalSearchPerson> {
    val shown = people.mapTo(HashSet()) { it.contact.userId }
    return results
        .filter { it.userId != currentUserId && !it.accountDeleted && it.userId !in shown }
        .distinctBy { it.userId }
        .map { GlobalSearchPerson(it, GlobalSearchPerson.Kind.Username) }
}

/** 页面主体：未输入 / 全部无结果 / 分段。 */
enum class V4GlobalSearchPhase { Idle, NoResults, Segments }

fun v4GlobalSearchPhase(state: GlobalSearchUiState): V4GlobalSearchPhase =
    when {
        state.query.isBlank() -> V4GlobalSearchPhase.Idle
        state.chats.isEmpty() && state.people.isEmpty() && state.usernames.isEmpty() && state.results.isEmpty() &&
            state.hasSearched && !state.isSearching && !state.isSearchingUsers && state.errorMessage == null -> V4GlobalSearchPhase.NoResults
        else -> V4GlobalSearchPhase.Segments
    }

/** 某个分段的主体。 */
enum class V4GlobalSearchBody { Loading, Error, Empty, Results }

fun v4GlobalSearchBody(state: GlobalSearchUiState, segment: V4GlobalSearchSegment): V4GlobalSearchBody {
    // 自动分段下服务端结果还没回来时，空的本机分段先显示加载（结果回来后可能自动切到有结果的分段）。
    val remotePending = !state.hasSearched || state.isSearching || state.isSearchingUsers
    if (state.segment == null && remotePending && v4GlobalSearchSegmentCount(state, segment) == 0) return V4GlobalSearchBody.Loading
    return when (segment) {
        V4GlobalSearchSegment.Chats -> if (state.chats.isEmpty()) V4GlobalSearchBody.Empty else V4GlobalSearchBody.Results
        V4GlobalSearchSegment.Contacts ->
            when {
                state.people.isNotEmpty() || state.usernames.isNotEmpty() -> V4GlobalSearchBody.Results
                state.isSearchingUsers || (!state.hasSearched && v4GlobalSearchShouldSearchUsers(state.query)) -> V4GlobalSearchBody.Loading
                else -> V4GlobalSearchBody.Empty
            }
        V4GlobalSearchSegment.Messages ->
            when {
                state.results.isNotEmpty() -> V4GlobalSearchBody.Results
                state.isSearching || !state.hasSearched -> V4GlobalSearchBody.Loading
                state.errorMessage != null -> V4GlobalSearchBody.Error
                else -> V4GlobalSearchBody.Empty
            }
    }
}

/**
 * 当前显示的分段：用户点选过就用点选的；否则默认“聊天”，“聊天”为空时落到第一个有结果的分段
 * （原型固定回到“聊天”，这里在“聊天”无结果时自动切到有结果的分段，免得多点一次）。
 */
fun v4GlobalSearchEffectiveSegment(state: GlobalSearchUiState): V4GlobalSearchSegment {
    state.segment?.let { return it }
    return V4GlobalSearchSegment.entries.firstOrNull { v4GlobalSearchSegmentCount(state, it) > 0 } ?: V4GlobalSearchSegment.Chats
}

/** 分段标签上的计数（0 不显示）。 */
fun v4GlobalSearchSegmentCount(state: GlobalSearchUiState, segment: V4GlobalSearchSegment): Int =
    when (segment) {
        V4GlobalSearchSegment.Chats -> state.chats.size
        V4GlobalSearchSegment.Contacts -> state.people.size + state.usernames.size
        V4GlobalSearchSegment.Messages -> state.results.size
    }
