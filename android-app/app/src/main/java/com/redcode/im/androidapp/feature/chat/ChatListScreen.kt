package com.redcode.im.androidapp.feature.chat

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.v4.V4ChatListScreen
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenu
import com.redcode.im.androidapp.ui.v4.shell.V4PlusMenuAction

/**
 * 会话列表入口。界面是 v4 的 [V4ChatListScreen]（011 T027）；这里保留 v3 时期的参数顺序，
 * 已有调用方与界面测试不需要改。
 *
 * 在导航外壳里使用时传 [onOpenPlusMenu]（“+”菜单由外壳画，盖住悬浮底栏）；单独使用（界面测试）时不传，
 * 由本页自己弹出同一份菜单并把各项转给 [onCreateGroup] / [onAddFriend] / [onOpenScan] / [onNewChat]。
 */
@Composable
fun ChatListScreen(
    viewModel: ChatListViewModel,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpenChat: (ChatSummary) -> Unit,
    onCreateGroup: () -> Unit = {},
    onOpenGlobalSearch: () -> Unit = {},
    onOpenScan: () -> Unit = {},
    onAddFriend: (() -> Unit)? = null,
    active: Boolean = true,
    /** 当前在线的用户 id（PresenceRepository）；只用于私聊头像在线点。 */
    onlineUserIds: Set<String> = emptySet(),
    onOpenPlusMenu: (() -> Unit)? = null,
    /** 打开“已归档”。 */
    onOpenArchive: () -> Unit = {},
    /** 打开“新建聊天”选人页。 */
    onNewChat: () -> Unit = {},
    /** 进入 / 退出编辑模式（外壳据此隐藏悬浮底栏，让出位置给编辑底栏）。 */
    onEditingChange: (Boolean) -> Unit = {},
    /** 011 T046：连接状态提示。 */
    connectionBanner: com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner =
        com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Hidden,
    /** 左右滑切页是否可用。 */
    swipeEnabled: Boolean = true,
    /** 分组状态，供外壳判断主 Tab 跟手的接手方。 */
    swipeInfo: com.redcode.im.androidapp.ui.v4.shell.V4ChatSwipeInfo? = null,
) {
    var localPlusMenuOpen by remember { mutableStateOf(false) }
    Box(Modifier.fillMaxSize()) {
        V4ChatListScreen(
            viewModel = viewModel,
            currentUserId = currentUserId,
            accessToken = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            onOpenChat = onOpenChat,
            onOpenGlobalSearch = onOpenGlobalSearch,
            onOpenPlusMenu = onOpenPlusMenu ?: { localPlusMenuOpen = true },
            onOpenArchive = onOpenArchive,
            onNewChat = onNewChat,
            active = active,
            onlineUserIds = onlineUserIds,
            onEditingChange = onEditingChange,
            connectionBanner = connectionBanner,
            swipeEnabled = swipeEnabled,
            swipeInfo = swipeInfo,
        )
        if (onOpenPlusMenu == null) {
            V4PlusMenu(
                visible = localPlusMenuOpen,
                onDismiss = { localPlusMenuOpen = false },
                onAction = { action ->
                    when (action) {
                        V4PlusMenuAction.NewChat -> onNewChat()
                        V4PlusMenuAction.NewGroup -> onCreateGroup()
                        V4PlusMenuAction.AddFriend -> onAddFriend?.invoke()
                        V4PlusMenuAction.Scan -> onOpenScan()
                    }
                },
            )
        }
    }
}

internal data class ChatListSections(
    val favorite: List<ChatSummary>,
    val pinned: List<ChatSummary>,
    val recent: List<ChatSummary>,
)

/** 列表顺序：收藏夹、置顶、其余（各段内保持数据层给出的时间倒序）。 */
internal fun chatListSections(chats: List<ChatSummary>): ChatListSections =
    ChatListSections(
        favorite = chats.filter { it.roomType == ChatRoomType.Favorite },
        pinned = chats.filter { it.isPinned && it.roomType != ChatRoomType.Favorite },
        recent = chats.filterNot { it.isPinned || it.roomType == ChatRoomType.Favorite },
    )
