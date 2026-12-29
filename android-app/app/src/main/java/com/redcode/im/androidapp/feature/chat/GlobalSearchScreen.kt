package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.FriendRemarks
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.friendAwareSenderName
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.v4.GlobalSearchPerson
import com.redcode.im.androidapp.feature.chat.v4.V4ChatChip
import com.redcode.im.androidapp.feature.chat.v4.V4ChatPageScaffold
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchBody
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchPhase
import com.redcode.im.androidapp.feature.chat.v4.V4GlobalSearchSegment
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchBody
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchChips
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchEffectiveSegment
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchKeyword
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchPeopleKeyword
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchPhase
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchSegmentCount
import com.redcode.im.androidapp.feature.chat.v4.v4GlobalSearchTime
import com.redcode.im.androidapp.feature.chat.v4.v4SearchSnippet
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.i18n.localizeChatPreview
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 全局搜索（v4，原型 `pages/chatlist.js` `search`，011 T047）：分组底色顶栏 + 搜索框；
 * 未输入时显示常用关键词与说明；输入后分段“聊天 / 联系人 / 消息”（带计数），边输边搜：
 * 本机的聊天与联系人、群成员即时出现，消息与 @用户名（`GET /users/search`）在停顿 300ms 后出现；
 * 三段都为空时只显示一个“没有找到结果”。点聊天 / 消息进入会话（消息定位到命中条），点联系人进入资料。
 */
@Composable
fun GlobalSearchScreen(
    viewModel: GlobalSearchViewModel,
    chats: List<ChatSummary>,
    onBack: () -> Unit,
    onOpenChat: (ChatSummary, String) -> Unit,
    onOpenConversation: (ChatSummary) -> Unit = {},
    onOpenPerson: (Contact) -> Unit = {},
    accessToken: String = "",
    avatarCacheRepository: AvatarCacheRepository? = null,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    val colors = V4Theme.colors
    val phase = v4GlobalSearchPhase(state)
    V4ChatPageScaffold(
        title = appString(R.string.search),
        onBack = onBack,
        backTag = "global-search-back",
        modifier = Modifier.testTag("global-search-screen"),
        header = {
            Row(
                Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 4.dp, bottom = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                V4SearchField(
                    value = state.query,
                    onValueChange = viewModel::onQueryChange,
                    placeholder = appString(R.string.v4_011m_search_placeholder),
                    onSearch = { viewModel.search() },
                    background = colors.sectionBackground,
                    // 合并子节点语义，使测试标签所在节点带输入动作（插桩 `performTextInput`）。
                    modifier = Modifier.weight(1f).semantics(mergeDescendants = true) {}.testTag("global-search-input"),
                )
            }
            if (phase != V4GlobalSearchPhase.Idle) {
                val segments = V4GlobalSearchSegment.entries
                V4SegmentedControl(
                    items =
                        segments.map { segment ->
                            V4SegmentItem(
                                label = appString(segment.labelRes()),
                                badge = v4GlobalSearchSegmentCount(state, segment).takeIf { it > 0 }?.toString(),
                            )
                        },
                    selectedIndex = segments.indexOf(v4GlobalSearchEffectiveSegment(state)),
                    onSelect = { viewModel.selectSegment(segments[it]) },
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp).testTag("global-search-segments"),
                )
            }
        },
    ) {
        when (phase) {
            V4GlobalSearchPhase.Idle -> IdleBody(state, onUse = viewModel::useSuggestion)
            V4GlobalSearchPhase.NoResults ->
                V4EmptyState(
                    title = appString(R.string.v4_011m_search_none_title),
                    text = appString(R.string.v4_011m_search_none_text, v4GlobalSearchKeyword(state.query)),
                    icon = R.drawable.v4_ic_search,
                    modifier = Modifier.testTag("global-search-empty"),
                )
            V4GlobalSearchPhase.Segments ->
                SegmentBody(
                    state = state,
                    chats = chats,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onRetry = viewModel::search,
                    onOpenChat = onOpenChat,
                    onOpenConversation = onOpenConversation,
                    onOpenPerson = onOpenPerson,
                )
        }
    }
}

private fun V4GlobalSearchSegment.labelRes(): Int =
    when (this) {
        V4GlobalSearchSegment.Chats -> R.string.v4_011m_search_seg_chats
        V4GlobalSearchSegment.Contacts -> R.string.v4_011m_search_seg_contacts
        V4GlobalSearchSegment.Messages -> R.string.v4_011m_search_seg_messages
    }

@Composable
private fun IdleBody(state: GlobalSearchUiState, onUse: (String) -> Unit) {
    val keywords = v4GlobalSearchChips(state.trendingKeywords.map { it.keyword })
    if (keywords.isNotEmpty()) {
        Column(Modifier.fillMaxWidth().testTag("search-trending-section")) {
            Text(
                appString(R.string.chat_common_keywords).uppercase(),
                style = V4Theme.typography.sectionTitle,
                color = V4Theme.colors.textSecondary,
                modifier = Modifier.padding(start = 32.dp, end = 32.dp, top = 14.dp, bottom = 8.dp),
            )
            ChipRow(keywords, tagPrefix = "search-trending", onUse = onUse)
        }
    }
    V4EmptyState(
        title = appString(R.string.v4_011m_search_idle_title),
        text = appString(R.string.v4_011m_search_idle_text),
        icon = R.drawable.v4_ic_search,
        modifier = Modifier.testTag("global-search-idle"),
    )
}

@Composable
private fun SegmentBody(
    state: GlobalSearchUiState,
    chats: List<ChatSummary>,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onRetry: () -> Unit,
    onOpenChat: (ChatSummary, String) -> Unit,
    onOpenConversation: (ChatSummary) -> Unit,
    onOpenPerson: (Contact) -> Unit,
) {
    val segment = v4GlobalSearchEffectiveSegment(state)
    val body = v4GlobalSearchBody(state, segment)
    Column(Modifier.fillMaxWidth().testTag("global-search-segment-${segment.name.lowercase()}")) {
        when (body) {
            V4GlobalSearchBody.Loading ->
                V4Loading(text = appString(R.string.chat_searching), modifier = Modifier.padding(top = 24.dp).testTag("global-search-loading"))
            V4GlobalSearchBody.Error ->
                V4ErrorState(
                    title = appString(R.string.g1_search_failed_retry),
                    text = state.errorMessage,
                    actionLabel = appString(R.string.retry),
                    onRetry = onRetry,
                    modifier = Modifier.testTag("global-search-error"),
                )
            V4GlobalSearchBody.Empty ->
                V4EmptyState(
                    title =
                        appString(
                            when (segment) {
                                V4GlobalSearchSegment.Chats -> R.string.v4_011m_search_empty_chats
                                V4GlobalSearchSegment.Contacts -> R.string.v4_011m_search_empty_contacts
                                V4GlobalSearchSegment.Messages -> R.string.v4_011m_search_empty_messages
                            },
                        ),
                    text = appString(R.string.v4_011m_search_empty_text),
                    icon = R.drawable.v4_ic_search,
                    modifier = Modifier.testTag("global-search-segment-empty"),
                )
            V4GlobalSearchBody.Results ->
                when (segment) {
                    V4GlobalSearchSegment.Chats ->
                        V4Section {
                            state.chats.forEachIndexed { index, chat ->
                                ChatHitRow(chat, state.query, index > 0, accessToken, avatarCacheRepository) { onOpenConversation(chat) }
                            }
                        }
                    V4GlobalSearchSegment.Contacts -> {
                        if (state.people.isNotEmpty()) {
                            V4Section(title = appString(R.string.v4_011m_search_section_people), modifier = Modifier.testTag("global-search-people")) {
                                state.people.forEachIndexed { index, person ->
                                    PersonRow(person, state.query, index > 0, accessToken, avatarCacheRepository) { onOpenPerson(person.contact) }
                                }
                            }
                        }
                        if (state.usernames.isNotEmpty()) {
                            V4Section(title = appString(R.string.v4_011m_search_section_usernames), modifier = Modifier.testTag("global-search-usernames")) {
                                state.usernames.forEachIndexed { index, person ->
                                    PersonRow(person, state.query, index > 0, accessToken, avatarCacheRepository) { onOpenPerson(person.contact) }
                                }
                            }
                        } else if (state.isSearchingUsers) {
                            V4Loading(text = appString(R.string.chat_searching), modifier = Modifier.padding(top = 12.dp).testTag("global-search-users-loading"))
                        }
                    }
                    V4GlobalSearchSegment.Messages ->
                        V4Section(title = appString(R.string.chat_search_result_count, state.results.size)) {
                            state.results.forEachIndexed { index, result ->
                                SearchResultRow(
                                    result = result,
                                    chat = chats.firstOrNull { it.roomId == result.roomId },
                                    query = v4GlobalSearchKeyword(state.query),
                                    divider = index > 0,
                                    onClick = {
                                        val chat =
                                            chats.firstOrNull { it.roomId == result.roomId }
                                                ?: ChatSummary(
                                                    roomId = result.roomId,
                                                    title = result.roomName.ifBlank { result.roomId },
                                                    roomType = ChatRoomType.Group,
                                                    lastMessagePreview = localizeChatPreview(result.content).orEmpty(),
                                                    updatedAt = result.timestamp,
                                                )
                                        onOpenChat(chat, result.id)
                                    },
                                )
                            }
                        }
                }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ChipRow(values: List<String>, tagPrefix: String, onUse: (String) -> Unit) {
    FlowRow(
        Modifier.fillMaxWidth().padding(horizontal = 16.dp, vertical = 2.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        values.forEach { value ->
            V4ChatChip(text = value, onClick = { onUse(value) }, modifier = Modifier.testTag("$tagPrefix-$value"))
        }
    }
}

/** 结果行骨架（原型 `.cell.member.gs-row`）：42dp 头像 + 粗体名称（命中高亮）+ 次要说明。 */
@Composable
private fun HitRow(
    tag: String,
    divider: Boolean,
    onClick: () -> Unit,
    avatar: @Composable () -> Unit,
    title: androidx.compose.ui.text.AnnotatedString,
    subtitle: String?,
) {
    val colors = V4Theme.colors
    val separator = colors.separator
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 58.dp)
            .drawBehind {
                if (divider) drawLine(separator, Offset(70.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx())
            }
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 8.dp)
            .testTag(tag),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        avatar()
        Column(Modifier.padding(start = 12.dp).weight(1f)) {
            Text(title, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (!subtitle.isNullOrBlank()) {
                Text(subtitle, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
    }
}

@Composable
private fun ChatHitRow(
    chat: ChatSummary,
    query: String,
    divider: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onClick: () -> Unit,
) {
    val remarks by FriendRemarks.flow.collectAsState()
    val saved = chat.roomType == ChatRoomType.Favorite
    val title =
        when (chat.roomType) {
            ChatRoomType.Favorite -> appString(R.string.favorite_chat)
            ChatRoomType.Direct -> friendAwareSenderName(chat.friendUserId, chat.title, remarks)
            ChatRoomType.Group -> chat.title
        }
    val isRoom = chat.roomType != ChatRoomType.Direct
    HitRow(
        tag = "global-search-chat-${chat.roomId}",
        divider = divider,
        onClick = onClick,
        avatar = {
            V4CachedAvatar(
                kind = if (isRoom) CachedAvatarKind.Room else CachedAvatarKind.User,
                entityId = if (isRoom) chat.roomId else chat.friendUserId,
                objectKey = chat.avatarObjectKey,
                avatarUrl = chat.avatarUrl,
                name = title,
                token = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                size = 42.dp,
                saved = saved,
            )
        },
        title = buildHighlightedText(title, v4GlobalSearchKeyword(query), V4Theme.colors.accent),
        subtitle = localizeChatPreview(chat.lastMessagePreview),
    )
}

@Composable
private fun PersonRow(
    person: GlobalSearchPerson,
    query: String,
    divider: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onClick: () -> Unit,
) {
    val contact = person.contact
    val keyword = v4GlobalSearchPeopleKeyword(query)
    val subtitle =
        when (person.kind) {
            GlobalSearchPerson.Kind.GroupMember -> person.groupName?.let { appString(R.string.v4_011m_search_member_of, it) }
            else -> contact.accountName.takeIf { it.isNotBlank() }?.let { "@$it" }
        }
    HitRow(
        tag = "global-search-person-${person.kind.name.lowercase()}-${contact.userId}",
        divider = divider,
        onClick = onClick,
        avatar = {
            V4CachedAvatar(
                kind = CachedAvatarKind.User,
                entityId = contact.userId,
                objectKey = contact.avatarObjectKey,
                avatarUrl = contact.avatarUrl,
                name = contact.displayName,
                token = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                size = 42.dp,
            )
        },
        title = buildHighlightedText(contact.displayName, keyword, V4Theme.colors.accent),
        subtitle = subtitle,
    )
}

@Composable
private fun SearchResultRow(
    result: GlobalMessageSearchResult,
    chat: ChatSummary?,
    query: String,
    divider: Boolean,
    onClick: () -> Unit,
) {
    val colors = V4Theme.colors
    val friendRemarks by FriendRemarks.flow.collectAsState()
    val roomTitle = (chat?.title ?: result.roomName).ifBlank { result.roomId }
    val isRoom = chat?.roomType != ChatRoomType.Direct
    val sender = friendAwareSenderName(result.senderId, result.senderName, friendRemarks)
    val snippet = v4SearchSnippet("$sender: ${localizeChatPreview(result.content).orEmpty()}", query)
    val separator = colors.separator
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .drawBehind {
                if (divider) drawLine(separator, Offset(70.dp.toPx(), 0f), Offset(size.width, 0f), 1.dp.toPx())
            }
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 10.dp)
            .testTag("search-result-${result.id}"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        V4CachedAvatar(
            kind = if (isRoom) CachedAvatarKind.Room else CachedAvatarKind.User,
            entityId = if (isRoom) result.roomId else chat.friendUserId,
            objectKey = chat?.avatarObjectKey,
            avatarUrl = chat?.avatarUrl,
            name = roomTitle,
            token = "",
            avatarCacheRepository = null,
            size = 42.dp,
            saved = chat?.roomType == ChatRoomType.Favorite,
        )
        Column(Modifier.padding(start = 12.dp).weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    roomTitle,
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f),
                )
                Text(
                    v4GlobalSearchTime(result.timestamp),
                    style = V4Theme.typography.xs,
                    color = colors.textSecondary,
                    maxLines = 1,
                    modifier = Modifier.padding(start = 8.dp),
                )
            }
            Text(
                buildHighlightedText(snippet, query, colors.accent),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                maxLines = 2,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}
