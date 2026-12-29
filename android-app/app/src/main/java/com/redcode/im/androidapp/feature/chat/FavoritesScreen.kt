package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4AcctPill
import com.redcode.im.androidapp.feature.settings.v4.V4AcctScaffold
import com.redcode.im.androidapp.feature.settings.v4.v4AcctDivider
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 我的收藏（v4 外观，原型 `chat/saved`，011 T031）。原型的收藏夹是一个会话；v3 是“收藏的消息”列表，
 * 这里沿用 v3 的数据与行为（点开跳到原消息、逐条取消收藏），按 v4 分组列表画：类型图标圆 + 会话名 / 类型 · 时间 / 预览 + 取消收藏胶囊。
 */
@Composable
fun FavoritesScreen(
    viewModel: FavoritesViewModel,
    chats: List<ChatSummary> = emptyList(),
    onBack: () -> Unit,
    onOpenFavorite: (FavoriteMessage) -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    V4AcctScaffold(
        title = appString(R.string.g1_my_favorites),
        onBack = onBack,
        modifier = Modifier.testTag("favorites-screen"),
        backTag = "favorites-back",
    ) {
        state.removalError?.let { V4AcctNote(it, warn = true, textTag = "favorites-removal-error") }
        com.redcode.im.androidapp.ui.v4.V4ContentStateView(
            phase = v4FavoritesPhase(state).toContentPhase(state.errorMessage.orEmpty()),
            emptyTitle = appString(R.string.g1_no_favorites),
            emptyIcon = R.drawable.v4_ic_bookmark,
            emptyText = appString(R.string.g1_no_favorites_hint),
            onRetry = viewModel::refresh,
            loadingTag = "favorites-loading",
            errorTag = "favorites-error",
            retryTag = "favorites-retry",
            emptyTag = "favorites-empty",
        ) {
            Spacer(Modifier.height(8.dp))
            V4Section(modifier = Modifier.testTag("favorites-list")) {
                Column(Modifier.fillMaxWidth().testTag("favorites-items")) {
                    v4FavoriteRows(state, chats).forEachIndexed { index, row ->
                        FavoriteRow(
                            row = row,
                            divider = index > 0,
                            onClick = { onOpenFavorite(row.favorite) },
                            onRemove = { viewModel.removeFavorite(row.favorite) },
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun FavoriteRow(
    row: V4FavoriteRow,
    divider: Boolean,
    onClick: () -> Unit,
    onRemove: () -> Unit,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val id = row.favorite.messageId
    Row(
        Modifier
            .fillMaxWidth()
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4AcctDivider(divider, colors.separator, 70.dp)
            .padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        Row(
            Modifier
                .weight(1f)
                .clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
                .testTag("favorite-$id"),
            verticalAlignment = Alignment.Top,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Box(Modifier.size(44.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
                V4Icon(row.icon, contentDescription = appString(row.typeLabel), size = 22.dp, tint = colors.accent)
            }
            Column(Modifier.weight(1f)) {
                Text(
                    row.title ?: appString(R.string.g1_favorite_message),
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
                Text(
                    "${appString(row.typeLabel)} · ${favoriteTimeText(row.time)}",
                    style = V4Theme.typography.xs,
                    color = colors.textSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 2.dp),
                )
                Text(
                    row.preview ?: appString(R.string.message_deleted),
                    style = V4Theme.typography.sm,
                    color = colors.textSecondary,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.padding(top = 2.dp),
                )
            }
        }
        V4AcctPill(
            text = appString(v4FavoriteRemoveLabel(row.removing)),
            onClick = onRemove,
            modifier = Modifier.testTag("favorite-remove-$id"),
            danger = true,
            enabled = !row.removing,
            busy = row.removing,
        )
    }
}

@Composable
private fun favoriteTimeText(time: V4FavoriteTime): String =
    when (time) {
        is V4FavoriteTime.Today -> appString(R.string.g1_today_time, time.time)
        is V4FavoriteTime.Yesterday -> appString(R.string.g1_yesterday_time, time.time)
        is V4FavoriteTime.Date -> time.text
    }
