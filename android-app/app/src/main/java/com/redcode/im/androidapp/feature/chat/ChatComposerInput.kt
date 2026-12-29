package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.content.TransferableContent
import androidx.compose.foundation.content.contentReceiver
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.ui.text.style.TextOverflow
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.RoomMember
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.text.input.TextFieldLineLimits
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isShiftPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.TextRange
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.shape.RoundedCornerShape
import com.redcode.im.androidapp.feature.chat.v4.v4ComposerGlass
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguage
import com.redcode.im.androidapp.ui.i18n.appString

@OptIn(ExperimentalFoundationApi::class)
@Composable
internal fun ChatComposerInput(
    state: TextFieldState,
    onSend: () -> Boolean,
    enterToSend: Boolean,
    onReceiveContent: (TransferableContent) -> TransferableContent?,
    placeholder: String,
    modifier: Modifier = Modifier,
) {
    // v4：底由外层的玻璃胶囊提供（原型 `.cinput`），这里只画文字、占位与光标。
    val colors = V4Theme.colors
    val currentOnSend by rememberUpdatedState(onSend)
    val currentReceiver by rememberUpdatedState(onReceiveContent)
    BasicTextField(
        state = state,
        modifier = modifier
            .fillMaxWidth()
            .heightIn(min = 44.dp)
            .onPreviewKeyEvent { event ->
                if (enterToSend && event.key == Key.Enter && event.type == KeyEventType.KeyDown &&
                    !event.isShiftPressed && state.composition == null
                ) {
                    currentOnSend()
                    true
                } else {
                    false
                }
            }
            .contentReceiver { content -> currentReceiver(content) }
            .padding(vertical = 10.dp),
        textStyle = V4Theme.typography.md.copy(color = colors.text),
        cursorBrush = SolidColor(colors.accent),
        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
        onKeyboardAction = {
            currentOnSend()
        },
        lineLimits = TextFieldLineLimits.MultiLine(minHeightInLines = 1, maxHeightInLines = 4),
        decorator = { innerTextField ->
            Box(contentAlignment = Alignment.CenterStart) {
                if (state.text.isBlank()) {
                    Text(placeholder, style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1)
                }
                innerTextField()
            }
        },
    )
}

/**
 * 把输入框里光标处的词首 `@xxx` 替换为完整的 @所有人 记号并补一个空格；无可替换片段时返回 false。
 * 简体中文界面插入「@所有人 」，其他语言插入「@all 」。
 */
internal fun applyMentionAllSuggestion(state: TextFieldState, simplifiedChinese: Boolean): Boolean {
    val range = MentionAll.suggestionRange(state.text.toString(), state.selection.end) ?: return false
    val inserted = MentionAll.insertText(simplifiedChinese) + " "
    state.edit {
        replace(range.first, range.last + 1, inserted)
        selection = TextRange(range.first + inserted.length)
    }
    return true
}

/** 「@所有人」建议行显示条件：有权限，且已输入的文字是任一 @所有人 记号的前缀（空文字也算）。 */
internal fun mentionAllRowVisible(canMentionAll: Boolean, query: String): Boolean {
    if (!canMentionAll) return false
    val q = query.trim().lowercase(java.util.Locale.ROOT)
    return q.isEmpty() || MentionAll.suggestionTokens.any { it.startsWith(q) }
}

/** 把输入框里光标处的 `@xxx` 替换成候选成员的 `@用户名 `；无可替换片段时返回 false。 */
internal fun applyMentionMemberSuggestion(state: TextFieldState, candidate: MentionCandidate): Boolean {
    val text = state.text.toString()
    val query = MentionMembers.queryAt(text, state.selection.end) ?: return false
    val inserted = MentionMembers.insertionText(candidate)
    state.edit {
        replace(query.range.first, query.range.last + 1, inserted)
        selection = TextRange(query.range.first + inserted.length)
    }
    return true
}

private val MentionRowHeight = 44.dp
private const val MentionVisibleRows = 4

/**
 * 输入框上方的「@」建议面板（v4 玻璃，同 iOS）：仅在光标紧跟词首 `@` 时出现。
 * 群聊显示成员候选（头像 + 昵称，可按昵称 / 账号筛选），有权限时首行是「@所有人」；私聊没有成员候选，也不弹出。
 */
@Composable
internal fun MentionSuggestionPanel(
    state: TextFieldState,
    roomType: ChatRoomType,
    members: List<RoomMember>,
    selfUserId: String,
    canMentionAll: Boolean,
    avatar: @Composable (RoomMember) -> Unit,
    modifier: Modifier = Modifier,
) {
    if (roomType != ChatRoomType.Group || !state.selection.collapsed) return
    val text = state.text.toString()
    val cursor = state.selection.end
    val query = MentionMembers.queryAt(text, cursor) ?: return
    val candidates = MentionMembers.candidates(roomType, members, selfUserId, query.query)
    val showAll = mentionAllRowVisible(canMentionAll, query.query)
    if (!showAll && candidates.isEmpty()) return
    // 简体与繁体中文都插入「@所有人」（两种写法字形相同）。
    val simplifiedChinese = LocalAppLanguage.current.isChinese
    val colors = V4Theme.colors
    val rows = candidates.size + if (showAll) 1 else 0
    Box(modifier.fillMaxWidth().padding(horizontal = 12.dp, vertical = 4.dp)) {
        LazyColumn(
            Modifier
                .fillMaxWidth()
                .heightIn(max = MentionRowHeight * minOf(rows, MentionVisibleRows))
                .v4ComposerGlass(colors, RoundedCornerShape(18.dp))
                .testTag("mention-suggestions"),
        ) {
            if (showAll) {
                item(key = "mention-all") {
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .heightIn(min = MentionRowHeight)
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                                applyMentionAllSuggestion(state, simplifiedChinese)
                            }
                            .padding(horizontal = 14.dp)
                            .testTag("mention-all-suggestion"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        V4Icon(R.drawable.v4_ic_at, contentDescription = null, size = 20.dp, tint = colors.accent)
                        Text(
                            appString(R.string.mention_all_suggestion),
                            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                            color = colors.accent,
                        )
                    }
                }
            }
            items(candidates, key = { it.userId }) { candidate ->
                Row(
                    Modifier
                        .fillMaxWidth()
                        .heightIn(min = MentionRowHeight)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                            applyMentionMemberSuggestion(state, candidate)
                        }
                        .padding(horizontal = 14.dp, vertical = 6.dp)
                        .testTag("mention-member-${candidate.userId}"),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    avatar(candidate.member)
                    Text(
                        candidate.displayName,
                        style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium),
                        color = colors.text,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (candidate.token != candidate.displayName) {
                        Text("@${candidate.token}", style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                    }
                }
            }
        }
    }
}
