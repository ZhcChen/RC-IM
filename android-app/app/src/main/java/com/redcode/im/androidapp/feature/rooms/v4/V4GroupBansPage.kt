package com.redcode.im.androidapp.feature.rooms.v4

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedViewModel
import com.redcode.im.androidapp.core.model.GroupBan
import com.redcode.im.androidapp.feature.contacts.v4.V4Pill
import com.redcode.im.androidapp.feature.rooms.groupTime
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4Theme

/**
 * 群封禁名单（D15）：头像 + 昵称、原因、封禁时间、操作者、到期时间 / 永久；上滑加载下一页，
 * 每行“解除封禁”需确认。入口只对群主 / 管理员显示，服务端对其他人返回 403（页面显示可读错误）。
 */
@Composable
internal fun V4GroupBansPage(context: V4GxContext, roomId: String) {
    val viewModel = rememberOwnedViewModel(roomId) { V4GroupBansViewModel(roomId, context.roomRepository) }
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    var unbanTarget by remember { mutableStateOf<GroupBan?>(null) }
    LaunchedEffect(roomId) { viewModel.load() }
    LaunchedEffect(state.toast) {
        state.toast?.let {
            context.toast.show(it)
            viewModel.consumeToast()
        }
    }
    V4GxScaffold(
        title = appString(R.string.v4_groups_bans_title),
        onBack = context.nav::back,
        modifier = Modifier.testTag("group-bans-screen"),
        overlay = {
            V4Alert(
                visible = unbanTarget != null,
                title = unbanTarget?.let { AppText.string(R.string.v4_groups_unban_title, it.displayName) } ?: "",
                text = appString(R.string.v4_groups_unban_body),
                confirmLabel = appString(R.string.v4_groups_unban_confirm),
                confirmTestTag = "group-unban-confirm",
                onConfirm = {
                    unbanTarget?.let(viewModel::unban)
                    unbanTarget = null
                },
                onDismiss = { unbanTarget = null },
            )
        },
    ) {
        when (val phase = state.phase) {
            V4GroupBansUiState.Phase.Loading -> V4Loading(Modifier.fillMaxWidth().padding(top = 80.dp).testTag("group-bans-loading"))
            is V4GroupBansUiState.Phase.Failed ->
                V4ErrorState(
                    title = appString(R.string.v4_groups_bans_load_failed),
                    modifier = Modifier.testTag("group-bans-error"),
                    text = phase.message,
                    actionLabel = appString(R.string.retry),
                    onRetry = viewModel::load,
                )
            V4GroupBansUiState.Phase.Loaded ->
                if (state.bans.isEmpty()) {
                    V4EmptyState(
                        title = appString(R.string.v4_groups_bans_empty_title),
                        modifier = Modifier.testTag("group-bans-empty"),
                        icon = R.drawable.v4_ic_user_minus,
                        text = appString(R.string.v4_groups_bans_empty_text),
                    )
                } else {
                    LazyColumn(modifier = Modifier.fillMaxSize().testTag("group-bans-list")) {
                        item(key = "title") { V4GxSectionTitle(AppText.string(R.string.v4_groups_bans_count, state.total.coerceAtLeast(state.bans.size.toLong()))) }
                        item(key = "card") {
                            V4GxCard {
                                state.bans.forEachIndexed { index, ban ->
                                    V4GroupBanRow(
                                        ban = ban,
                                        accessToken = context.accessToken,
                                        context = context,
                                        divider = index > 0,
                                        busy = state.busyUserId != null,
                                        onUnban = { unbanTarget = ban },
                                    )
                                }
                            }
                        }
                        // 列表末尾的哨兵：滚动到底才会组合，触发加载下一页；失败后停止自动加载，改为手动重试。
                        if (state.hasMore) {
                            item(key = "more") {
                                val message = state.loadMoreError
                                if (message == null) {
                                    LaunchedEffect(state.nextCursor) { viewModel.loadMore() }
                                    V4Loading(Modifier.fillMaxWidth().padding(vertical = 16.dp).testTag("group-bans-loading-more"))
                                } else {
                                    Column(Modifier.fillMaxWidth().padding(16.dp).testTag("group-bans-more-error"), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                        Text(message, style = V4Theme.typography.sm, color = V4Theme.colors.danger)
                                        V4Pill(appString(R.string.retry), viewModel::loadMore, Modifier.testTag("group-bans-more-retry"))
                                    }
                                }
                            }
                        }
                        item(key = "spacer") { V4GxBottomSpacer() }
                    }
                }
        }
    }
}

@Composable
private fun V4GroupBanRow(
    ban: GroupBan,
    accessToken: String,
    context: V4GxContext,
    divider: Boolean,
    busy: Boolean,
    onUnban: () -> Unit,
) {
    val colors = V4Theme.colors
    Row(
        Modifier.fillMaxWidth().heightIn(min = 64.dp).v4GxDivider(divider, colors.separator, 68.dp).padding(horizontal = 14.dp, vertical = 10.dp).testTag("group-ban-${ban.userId}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(CachedAvatarKind.User, ban.userId, ban.avatarObjectKey, ban.displayName, accessToken, context.avatarCacheRepository, size = 42.dp)
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(2.dp)) {
            Text(ban.displayName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
            V4GroupBanPresentation.detailLines(ban).forEach { line ->
                Text(line, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 2, overflow = TextOverflow.Ellipsis)
            }
        }
        V4Pill(appString(R.string.v4_groups_bans_unban), onUnban, Modifier.testTag("group-unban-${ban.userId}"), enabled = !busy)
    }
}

/** 封禁行的说明文字：原因、封禁时间与操作者、到期时间 / 永久。 */
internal object V4GroupBanPresentation {
    fun detailLines(ban: GroupBan): List<String> =
        buildList {
            add(ban.reason?.let { AppText.string(R.string.v4_groups_bans_reason, it) } ?: AppText.string(R.string.v4_groups_bans_no_reason))
            add(
                listOfNotNull(
                    ban.bannedAt?.let { AppText.string(R.string.v4_groups_bans_banned_at, groupTime(it)) },
                    ban.bannedByDisplayName?.let { AppText.string(R.string.v4_groups_bans_by, it) },
                ).joinToString(" · "),
            )
            add(ban.expiresAt?.let { AppText.string(R.string.v4_groups_bans_expires, groupTime(it)) } ?: AppText.string(R.string.v4_groups_bans_permanent))
        }.filter { it.isNotBlank() }
}
