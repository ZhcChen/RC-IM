package com.redcode.im.androidapp.feature.chat.v4

import androidx.compose.runtime.derivedStateOf

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.InlineTextContent
import androidx.compose.foundation.text.appendInlineContent
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.compositeOver
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.layout
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.positionInRoot
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.layout.positionInParent
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.Placeholder
import androidx.compose.ui.text.PlaceholderVerticalAlign
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FriendRemarks
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.chat.ChatListViewModel
import com.redcode.im.androidapp.feature.chat.chatListSections
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguage
import com.redcode.im.androidapp.ui.i18n.appPlural
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.i18n.localizeChatPreview
import com.redcode.im.androidapp.ui.i18n.localizedText
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4AlertOption
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Badge
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Check
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4GlassState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.rememberV4GlassState
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.shell.LocalV4ShellInsets
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome
import com.redcode.im.androidapp.ui.v4.shell.V4ShellTab
import com.redcode.im.androidapp.ui.v4.shell.V4FollowPages
import com.redcode.im.androidapp.ui.v4.shell.V4FollowPositionState
import com.redcode.im.androidapp.ui.v4.shell.V4SwipeOwner
import com.redcode.im.androidapp.ui.v4.shell.V4ChatSwipeInfo
import com.redcode.im.androidapp.ui.v4.shell.V4TabSwipeAction
import com.redcode.im.androidapp.ui.v4.shell.rememberV4FollowPosition
import com.redcode.im.androidapp.ui.v4.shell.v4ActiveWeight
import com.redcode.im.androidapp.ui.v4.shell.v4FollowPosition
import com.redcode.im.androidapp.ui.v4.shell.v4FollowSwipe
import com.redcode.im.androidapp.ui.v4.shell.v4MixColor
import com.redcode.im.androidapp.ui.v4.shell.v4PillBounds
import com.redcode.im.androidapp.ui.v4.shell.v4SettleTarget
import com.redcode.im.androidapp.ui.v4.shell.v4SwipeOwner
import com.redcode.im.androidapp.ui.v4.shell.v4TabSwipeDecision
import com.redcode.im.androidapp.ui.v4.v4Glass
import com.redcode.im.androidapp.ui.v4.v4GlassSource
import java.time.Instant
import java.util.Locale
import kotlin.math.roundToInt
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/** 待确认的删除：一个或多个会话。 */
private data class PendingDelete(val chats: List<ChatSummary>, val archived: Boolean)

/**
 * v4 会话列表（011 T027，原型 `mobile/pages/chatlist.js` 的 `chats`）：顶栏（编辑 / 标题 / “+”）、搜索入口、
 * 悬浮玻璃分组胶囊、会话行（长按进入选择模式）、已归档入口、选择模式（多选，操作在顶栏：置顶 / 静音 / 已读 / 归档 / 删除，
 * 未选时为“全部已读”；左右滑切分组 / Tab）、空 / 加载 / 错误态。数据与动作全部来自 [ChatListViewModel]。
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun V4ChatListScreen(
    viewModel: ChatListViewModel,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpenChat: (ChatSummary) -> Unit,
    onOpenGlobalSearch: () -> Unit,
    onOpenPlusMenu: () -> Unit,
    onOpenArchive: () -> Unit,
    onNewChat: () -> Unit,
    active: Boolean,
    onlineUserIds: Set<String>,
    onEditingChange: (Boolean) -> Unit,
    /** 011 T046：连接状态提示（等待网络 / 连接中），显示在标题位置。 */
    connectionBanner: V4ConnectionBanner = V4ConnectionBanner.Hidden,
    /** 左右滑切页是否可用（外壳在子页、弹层、键盘弹出时传 false）。 */
    swipeEnabled: Boolean = true,
    /** 把分组状态交给外壳：分组到头继续往外滑时，由外壳让整页主 Tab 跟手切换。 */
    swipeInfo: V4ChatSwipeInfo? = null,
) {
    val shellInsets = LocalV4ShellInsets.current
    val colors = V4Theme.colors
    val chats by viewModel.uiChats.collectAsStateWithLifecycle()
    val errorMessage by viewModel.errorMessage.collectAsStateWithLifecycle()
    val folders by viewModel.folders.collectAsStateWithLifecycle()
    val markUnreadSupported by viewModel.markUnreadSupported.collectAsStateWithLifecycle()
    val archivedChats by viewModel.archivedChats.collectAsStateWithLifecycle()
    val initialLoadDone by viewModel.initialLoadDone.collectAsStateWithLifecycle()
    val notice by viewModel.notice.collectAsStateWithLifecycle()
    val remarks by FriendRemarks.flow.collectAsStateWithLifecycle()

    var selectedFolderKey by rememberSaveable { mutableStateOf(V4BuiltInFolder.All.key) }
    var pendingDelete by remember { mutableStateOf<PendingDelete?>(null) }
    var editing by rememberSaveable { mutableStateOf(false) }
    val selection = remember { mutableStateMapOf<String, Boolean>() }
    val toast = rememberV4ToastState()
    val folderGlass = rememberV4GlassState()

    LaunchedEffect(active) {
        if (active) {
            viewModel.refreshNow()
            viewModel.refreshFolders()
            while (true) {
                delay(10_000)
                viewModel.refreshNow()
            }
        }
    }
    LaunchedEffect(editing) {
        onEditingChange(editing)
        if (!editing) selection.clear()
    }
    val noticeText = notice?.let { appString(it.messageRes) }
    LaunchedEffect(notice) {
        if (noticeText != null) {
            toast.show(noticeText)
            viewModel.consumeNotice()
        }
    }
    // 列表里已有会话时，加载 / 操作失败用轻提示，不挡住已缓存的会话；没有会话时走整页错误态。
    val errorText = errorMessage?.localizedText()
    LaunchedEffect(errorMessage, chats.isEmpty()) {
        if (errorText != null && chats.isNotEmpty()) toast.show(errorText)
    }

    val customerIds = remember(remarks) { v4CustomerUserIds(remarks) }
    val tabs = remember(folders) { v4FolderTabs(folders) }
    val selectedTab = v4SelectedFolder(tabs, selectedFolderKey)
    val ordered = remember(chats) { chatListSections(chats).let { it.favorite + it.pinned + it.recent } }
    val visible = remember(ordered, selectedTab, customerIds) { v4FilterChats(selectedTab, ordered, customerIds) }
    val body =
        v4ChatListBody(
            totalChats = chats.size,
            visibleChats = visible.size,
            initialLoadDone = initialLoadDone,
            hasError = errorMessage != null,
        )
    // 会话消失（被归档 / 删除 / 筛掉）后，对应的选中项一并清掉。
    LaunchedEffect(visible) {
        val ids = visible.mapTo(HashSet()) { it.roomId }
        selection.keys.filterNot { it in ids }.forEach { selection.remove(it) }
    }
    val selectedChats = visible.filter { selection[it.roomId] == true }
    val savedTitle = appString(R.string.favorite_chat)
    val emptyPreview = appString(R.string.no_messages)
    val yesterday = appString(R.string.yesterday)
    val locale = Locale.forLanguageTag(LocalAppLanguage.current.languageTag)
    val now = remember(chats) { Instant.now() }

    val density = LocalDensity.current
    val imeInsets = WindowInsets.ime
    val imeVisible by remember(imeInsets, density) { derivedStateOf { imeInsets.getBottom(density) > 0 } }
    val swipeActive = swipeEnabled && active && pendingDelete == null && !imeVisible
    val folderIndex = tabs.indexOfFirst { it.key == selectedTab.key }.coerceAtLeast(0)
    val scope = rememberCoroutineScope()
    val position = rememberV4FollowPosition(folderIndex.toFloat())
    var pageWidthPx by remember { mutableStateOf(0f) }
    var dragStartIndex by remember { mutableStateOf(0) }
    var dragStartPosition by remember { mutableStateOf(0f) }
    // 分组栏区域（根坐标）不参与整页切页，横向滚动归它自己。
    var folderBarRect by remember { mutableStateOf<androidx.compose.ui.geometry.Rect?>(null) }
    var screenOrigin by remember { mutableStateOf(Offset.Zero) }
    // 选中分组变化（点击 tab、松手吸附）时，位置带动画移到新页；手指拖动中由手势直接驱动。
    if (swipeInfo != null) {
        SideEffect {
            swipeInfo.folderPosition = { position.value }
            swipeInfo.folderCount = tabs.size
        }
    }
    LaunchedEffect(folderIndex, tabs.size) {
        if (!position.dragging) position.settleTo(folderIndex.toFloat())
    }
    V4ShellChrome {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.bg)
                .onGloballyPositioned { pageWidthPx = it.size.width.toFloat(); screenOrigin = it.positionInRoot() }
                .v4FollowSwipe(
                    enabled = swipeActive && !editing,
                    pageWidthPx = { pageWidthPx },
                    ignoreDownAt = { p -> folderBarRect?.contains(p + screenOrigin) == true },
                    ownerFor = { direction -> v4SwipeOwner(position.value.roundToInt(), direction, tabs.size) },
                    onFollowStart = {
                        // 吸附动画进行中再次按下：从当前动画位置接续，不跳。
                        dragStartPosition = position.value
                        dragStartIndex = position.value.roundToInt().coerceIn(0, tabs.size - 1)
                        position.beginDrag()
                    },
                    onDrag = { dx ->
                        scope.launch { position.dragTo(v4FollowPosition(dragStartPosition, dx, pageWidthPx, tabs.size)) }
                    },
                    onFollowEnd = { dxPx, vx ->
                        position.endDrag()
                        val widthDp = pageWidthPx / density.density
                        val target =
                            v4SettleTarget(
                                startIndex = dragStartIndex,
                                position = v4FollowPosition(dragStartPosition, dxPx, pageWidthPx, tabs.size),
                                velocityDpPerSec = vx,
                                pageWidthDp = widthDp,
                                count = tabs.size,
                            )
                        position.pendingVelocity = if (widthDp > 0f) -vx / widthDp else 0f
                        if (target != folderIndex) {
                            selectedFolderKey = tabs[target].key
                        } else {
                            scope.launch { position.settleTo(target.toFloat()) }
                        }
                    },
                    onRelease = { dx, dy, vx ->
                        // 边界外滑或未跟手：与原先一致，松手后才切换（分组到头时切底部 Tab）。
                        when (
                            val action =
                                v4TabSwipeDecision(
                                    dxDp = dx,
                                    dyDp = dy,
                                    velocityXDpPerSec = vx,
                                    tab = V4ShellTab.Chats,
                                    folderIndex = folderIndex,
                                    folderCount = tabs.size,
                                    selectionMode = editing,
                                )
                        ) {
                            is V4TabSwipeAction.SwitchFolder -> selectedFolderKey = tabs[folderIndex + action.delta].key
                            // 分组到头继续滑切主 Tab：由外壳的整页跟手接手，这里不再处理。
                            is V4TabSwipeAction.SwitchTab -> Unit
                            V4TabSwipeAction.None -> Unit
                        }
                    },
                )
                .testTag("chat-list"),
        ) {
            Column(Modifier.fillMaxSize()) {
                val connectionText = v4ConnectionBannerText(connectionBanner).takeUnless { editing && selectedChats.isNotEmpty() }
                val hasSelection = editing && selectedChats.isNotEmpty()
                V4TopBar(
                    title = if (hasSelection) null else appString(R.string.nav_chats),
                    modifier = Modifier.testTag("v4-top-bar-chats"),
                    center =
                        connectionText?.let { text ->
                            {
                                V4ConnectionStatusLabel(
                                    text = text,
                                    style = V4Theme.typography.title,
                                    color = colors.text,
                                    spinnerSize = 14.dp,
                                    gap = 8.dp,
                                )
                            }
                        },
                    navigation = {
                        if (chats.isNotEmpty()) {
                            V4RoundButton(
                                onClick = { editing = !editing },
                                text = appString(if (editing) R.string.v4_chat_done else R.string.v4_chat_edit),
                                modifier = Modifier.testTag("chat-list-edit"),
                            )
                        }
                        // 选择模式：计数紧跟“完成”（Telegram 风格），中间留给右侧操作按钮。
                        if (hasSelection) {
                            Text(
                                appString(R.string.v4_chat_selected_count, selectedChats.size),
                                style = V4Theme.typography.title,
                                color = colors.text,
                                maxLines = 1,
                                modifier = Modifier.padding(start = 6.dp).testTag("chat-select-count"),
                            )
                        }
                    },
                    actions = {
                        if (!editing) {
                            V4RoundButton(
                                onClick = onOpenPlusMenu,
                                icon = R.drawable.v4_ic_plus,
                                contentDescription = appString(R.string.v4_nav_new),
                                modifier = Modifier.testTag("chat-list-menu"),
                            )
                        } else if (!hasSelection) {
                            V4RoundButton(
                                onClick = { viewModel.markAllRead() },
                                icon = R.drawable.v4_ic_checks,
                                contentDescription = appString(R.string.v4_chat_read_all),
                                modifier = Modifier.testTag("chat-edit-read"),
                            )
                        } else {
                            val allPinned = selectedChats.all { it.isPinned }
                            val mutable = selectedChats.filter { it.roomType != ChatRoomType.Favorite }
                            val allMuted = mutable.isNotEmpty() && mutable.all { it.isMuted }
                            val pinAction = if (allPinned) V4ChatMenuAction.Unpin else V4ChatMenuAction.Pin
                            V4RoundButton(
                                onClick = {
                                    selectedChats.forEach { viewModel.setPinnedWithNotice(it, pinned = !allPinned) }
                                    editing = false
                                },
                                icon = pinAction.iconRes,
                                contentDescription = appString(pinAction.labelRes),
                                modifier = Modifier.testTag("chat-edit-pin"),
                            )
                            if (mutable.isNotEmpty()) {
                                val muteAction = if (allMuted) V4ChatMenuAction.Unmute else V4ChatMenuAction.Mute
                                V4RoundButton(
                                    onClick = {
                                        mutable.forEach { viewModel.setMutedWithNotice(it, muted = !allMuted) }
                                        editing = false
                                    },
                                    icon = muteAction.iconRes,
                                    contentDescription = appString(muteAction.labelRes),
                                    modifier = Modifier.testTag("chat-edit-mute"),
                                )
                            }
                            V4RoundButton(
                                onClick = {
                                    viewModel.markChatsRead(selectedChats)
                                    selection.clear()
                                },
                                icon = R.drawable.v4_ic_checks,
                                contentDescription = appString(R.string.v4_chat_mark_read),
                                modifier = Modifier.testTag("chat-edit-read"),
                            )
                            if (mutable.isNotEmpty()) {
                                V4RoundButton(
                                    onClick = {
                                        viewModel.archiveChats(mutable)
                                        editing = false
                                    },
                                    icon = R.drawable.v4_ic_archive,
                                    contentDescription = appString(R.string.v4_chat_archive),
                                    modifier = Modifier.testTag("chat-edit-archive"),
                                )
                                V4RoundButton(
                                    onClick = { pendingDelete = PendingDelete(mutable, archived = false) },
                                    icon = R.drawable.v4_ic_trash,
                                    contentDescription = appString(R.string.v4_chat_delete),
                                    modifier = Modifier.testTag("chat-edit-delete"),
                                )
                            }
                        }
                    },
                )
                V4SearchEntry(
                    onClick = onOpenGlobalSearch,
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 6.dp).testTag("chat-search"),
                )
                Box(Modifier.weight(1f).fillMaxWidth()) {
                    V4FollowPages(
                        position = position,
                        count = tabs.size,
                        pageKey = { tabs[it].key },
                        modifier = Modifier.v4GlassSource(folderGlass),
                    ) { index ->
                        val pageTab = tabs[index]
                        val pageVisible = remember(ordered, pageTab, customerIds) { v4FilterChats(pageTab, ordered, customerIds) }
                        val pageBody =
                            v4ChatListBody(
                                totalChats = chats.size,
                                visibleChats = pageVisible.size,
                                initialLoadDone = initialLoadDone,
                                hasError = errorMessage != null,
                            )
                        when (pageBody) {
                            V4ChatListBody.Loading -> V4Loading(Modifier.align(Alignment.Center).testTag("chat-list-loading"), text = appString(R.string.v4_loading))
                            V4ChatListBody.Error ->
                                V4ErrorState(
                                    title = appString(R.string.v4_chat_load_failed),
                                    text = errorText,
                                    actionLabel = appString(R.string.v4_action_retry),
                                    onRetry = viewModel::retryLoad,
                                    modifier = Modifier.align(Alignment.Center).padding(bottom = 96.dp).testTag("chat-list-error"),
                                )
                            V4ChatListBody.Empty ->
                                V4EmptyState(
                                    title = appString(R.string.v4_chat_empty_title),
                                    text = appString(R.string.v4_chat_empty_text),
                                    actionLabel = appString(R.string.v4_chat_start_chat),
                                    onAction = onNewChat,
                                    modifier = Modifier.align(Alignment.Center).padding(bottom = 96.dp).testTag("chat-list-empty"),
                                )
                            V4ChatListBody.FolderEmpty, V4ChatListBody.List -> {
                                val showArchiveRow = pageTab.builtIn == V4BuiltInFolder.All && archivedChats.isNotEmpty() && !editing
                                LazyColumn(
                                    modifier = Modifier.fillMaxSize().testTag("chat-list-viewport"),
                                    contentPadding = PaddingValues(top = 50.dp, bottom = shellInsets.tabContentBottom + 16.dp),
                                ) {
                                    // 011 T052：系统通知关闭时的顶部横幅（原型 `.cl-banner`），只在“全部”页、非编辑态显示。
                                    if (pageTab.builtIn == V4BuiltInFolder.All && !editing) {
                                        item(key = "notify-banner") { V4NotificationsOffBanner() }
                                    }
                                    if (showArchiveRow) {
                                        item(key = "archive-entry") { V4ArchiveEntryRow(archivedChats, remarks, onOpenArchive) }
                                    }
                                    if (pageBody == V4ChatListBody.FolderEmpty) {
                                        item(key = "folder-empty") {
                                            val label = pageTab.serverLabel ?: appString(pageTab.builtIn!!.labelRes)
                                            V4EmptyState(
                                                title = appString(R.string.v4_chat_folder_empty_title, label),
                                                text = appString(R.string.v4_chat_folder_empty_text),
                                                icon = R.drawable.v4_ic_folder,
                                                modifier = Modifier.fillMaxWidth().padding(top = 48.dp).testTag("chat-list-folder-empty"),
                                            )
                                        }
                                    }
                                    items(pageVisible, key = { it.roomId }) { chat ->
                                        val state =
                                            v4ChatRowState(
                                                chat = chat,
                                                currentUserId = currentUserId,
                                                remarks = remarks,
                                                savedTitle = savedTitle,
                                                previewText = localizeChatPreview(chat.lastMessagePreview).orEmpty().ifBlank { emptyPreview },
                                            )
                                            V4ChatRow(
                                                chat = chat,
                                                state = state,
                                                timeText = v4ChatRowTime(chat.updatedAt, now, yesterday, locale),
                                                accessToken = accessToken,
                                                avatarCacheRepository = avatarCacheRepository,
                                                online = chat.roomType == ChatRoomType.Direct && chat.friendUserId in onlineUserIds,
                                                divider = chat.roomId != pageVisible.last().roomId,
                                                selecting = editing,
                                                selected = selection[chat.roomId] == true,
                                                onClick = {
                                                    when {
                                                        editing -> selection[chat.roomId] = selection[chat.roomId] != true
                                                        else -> onOpenChat(chat.copy(title = state.title))
                                                    }
                                                },
                                                // 长按进入选择模式并选中该行（Telegram 风格），操作在顶栏。
                                                onLongClick = {
                                                    if (!editing) {
                                                        editing = true
                                                        selection[chat.roomId] = true
                                                    }
                                                },
                                            )
                                    }
                                }
                            }
                        }
                    }
                    if (body == V4ChatListBody.FolderEmpty || body == V4ChatListBody.List) {
                        // 对照 iOS：分组胶囊后面垫一条由底色渐隐到透明的蒙版，会话行上滚到搜索框与胶囊之间时被盖住。
                        // 高度 = 上边距 4 + 胶囊 40 + 下边距 8；通栏、不拦截触摸。
                        val bg = V4Theme.colors.bg
                        Box(
                            Modifier
                                .align(Alignment.TopCenter)
                                .fillMaxWidth()
                                .height(52.dp)
                                .background(
                                    Brush.verticalGradient(
                                        colorStops =
                                            arrayOf(
                                                0f to bg,
                                                0.2f to bg.copy(alpha = 0.8f),
                                                0.6f to bg.copy(alpha = 0.3f),
                                                1f to bg.copy(alpha = 0f),
                                            ),
                                    ),
                                )
                                .testTag("chat-folder-scrim"),
                        )
                        androidx.compose.runtime.DisposableEffect(swipeInfo) {
                            onDispose {
                                folderBarRect = null
                                swipeInfo?.folderBarRect = null
                            }
                        }
                        V4FolderBar(
                            tabs = tabs,
                            selectedKey = selectedTab.key,
                            position = position,
                            badgeCount = { v4FolderBadgeCount(it, chats, customerIds) },
                            onSelect = {
                                selectedFolderKey = it.key
                            },
                            glassState = folderGlass,
                            modifier =
                                Modifier
                                    .align(Alignment.TopCenter)
                                    .padding(top = 4.dp, start = 16.dp, end = 16.dp)
                                    .onGloballyPositioned {
                                        folderBarRect = it.boundsInRoot()
                                        swipeInfo?.folderBarRect = folderBarRect
                                    },
                        )
                    }
                }
            }
            V4ToastHost(toast)
        }
        pendingDelete?.let { pending ->
            V4DeleteChatsOverlay(
                pending = pending.chats,
                onConfirm = { forPeer ->
                    viewModel.deleteChats(pending.chats, leaveGroups = !pending.archived, forPeer = forPeer)
                    editing = false
                },
                onDismissed = { pendingDelete = null },
            )
        }
    }
}

private fun performMenuAction(viewModel: ChatListViewModel, action: V4ChatMenuAction, chat: ChatSummary) {
    when (action) {
        V4ChatMenuAction.Pin -> viewModel.setPinnedWithNotice(chat, pinned = true)
        V4ChatMenuAction.Unpin -> viewModel.setPinnedWithNotice(chat, pinned = false)
        V4ChatMenuAction.Mute -> viewModel.setMutedWithNotice(chat, muted = true)
        V4ChatMenuAction.Unmute -> viewModel.setMutedWithNotice(chat, muted = false)
        V4ChatMenuAction.MarkRead -> viewModel.markChatRead(chat)
        V4ChatMenuAction.MarkUnread -> viewModel.markChatUnread(chat)
        V4ChatMenuAction.Archive -> viewModel.archiveChats(listOf(chat))
        V4ChatMenuAction.Unarchive -> viewModel.unarchiveChat(chat)
        // 删除类操作先确认，由调用方处理。
        V4ChatMenuAction.Delete, V4ChatMenuAction.DeleteAndLeave -> Unit
    }
}

/** 长按菜单（原型 `K.sheet`，标题为会话名）。 */
@Composable
private fun V4ChatMenuOverlay(
    chat: ChatSummary,
    title: String,
    actions: List<V4ChatMenuAction>,
    onAction: (V4ChatMenuAction) -> Unit,
    onDismissed: () -> Unit,
) {
    val labels = actions.associateWith { appString(it.labelRes) }
    V4OverlayHost(onDismissed = onDismissed) { visible, dismiss ->
        Box(Modifier.fillMaxSize().testTag("chat-menu-${chat.roomId}")) {
            V4ActionSheet(
                visible = visible,
                title = title,
                actions = actions.map { action ->
                    V4SheetAction(label = labels.getValue(action), icon = action.iconRes, danger = action.danger) { onAction(action) }
                },
                onDismiss = dismiss,
            )
        }
    }
}

/**
 * 删除确认（原型 `openDelete`，019 FR-003）：删除聊天会清掉自己这边的历史；私聊单个会话可勾“同时为对方删除”，
 * 群聊为“退出并删除”。[allowForPeer] 为 false（已归档列表）时不提供为对方删除。
 */
@Composable
private fun V4DeleteChatsOverlay(
    pending: List<ChatSummary>,
    onConfirm: (forPeer: Boolean) -> Unit,
    onDismissed: () -> Unit,
    allowForPeer: Boolean = true,
    leaveGroup: Boolean = true,
) {
    val single = pending.singleOrNull()
    val group = single?.roomType == ChatRoomType.Group && leaveGroup
    var forPeer by remember { mutableStateOf(false) }
    val peerOption = allowForPeer && single?.roomType == ChatRoomType.Direct && !single.peerDeleted
    val title =
        when {
            single == null -> appPlural(R.plurals.v4_t052_pl_delete_chats_title, pending.size, pending.size)
            group -> appString(R.string.v4_chat_delete_leave_title)
            else -> appString(R.string.v4_chat_delete_title)
        }
    val text =
        when {
            single == null -> appString(R.string.v4_019c_delete_chats_text)
            group -> appString(R.string.v4_019c_delete_chat_leave_text, single.title)
            else -> appString(R.string.v4_019c_delete_chat_text, single.title)
        }
    val optionLabel = single?.let { appString(R.string.v4_019c_delete_for_peer, it.title) }.orEmpty()
    V4OverlayHost(onDismissed = onDismissed) { visible, dismiss ->
        V4Alert(
            visible = visible,
            title = title,
            text = text,
            confirmLabel = appString(if (group) R.string.v4_chat_delete_leave else R.string.v4_chat_delete),
            danger = true,
            onConfirm = { onConfirm(peerOption && forPeer) },
            onDismiss = dismiss,
            confirmTestTag = "chat-delete-confirm",
            option =
                if (peerOption) {
                    V4AlertOption(label = optionLabel, checked = forPeer, onCheckedChange = { forPeer = it }, testTag = "chat-delete-for-peer")
                } else {
                    null
                },
        )
    }
}

/** 搜索入口（原型 `.search`，只读，点击进入全局搜索）。 */
@Composable
internal fun V4SearchEntry(onClick: () -> Unit, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val dimens = V4Theme.dimens
    Row(
        modifier = modifier
            .fillMaxWidth()
            .height(dimens.searchHeight)
            .background(colors.controlTrack, RoundedCornerShape(dimens.searchRadius))
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        V4Icon(R.drawable.v4_ic_search, contentDescription = null, size = dimens.iconSm, tint = colors.textSecondary)
        Text(appString(R.string.v4_search_hint), style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1)
    }
}

/**
 * 分组胶囊（原型 `.folders.glass`）：悬浮玻璃，高 40、内边距 3、圆角 20；滑块为主色浅底，
 * 380ms 带轻回弹从旧位置滑到新位置；分组多时横向滚动并把选中项滚到中间。
 * 左右滑动切换由列表页统一处理（见 [v4TabSwipeDecision]），分组栏区域自身的横向滚动优先。
 */
@Composable
internal fun V4FolderBar(
    tabs: List<V4FolderTab>,
    selectedKey: String,
    position: V4FollowPositionState,
    badgeCount: (V4FolderTab) -> Int,
    onSelect: (V4FolderTab) -> Unit,
    glassState: V4GlassState,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val scroll = rememberScrollState()
    val bounds = remember { mutableStateMapOf<String, Pair<Float, Float>>() }
    var viewport by remember { mutableStateOf(0) }
    val lefts = { tabs.map { bounds[it.key]?.first } }
    val pillBounds = {
        val l = lefts()
        val w = tabs.map { bounds[it.key]?.second }
        if (l.any { it == null } || w.any { it == null }) null else v4PillBounds(position.value, l.map { it!! }, w.map { it!! })
    }
    // 位置（手指跟随或吸附动画）变化时，让胶囊中心尽量留在可视区中间；分组多到要横向滚动时才有效果。
    LaunchedEffect(tabs, viewport) {
        snapshotFlow { pillBounds() }.collect { b ->
            val (x, w) = b ?: return@collect
            scroll.scrollTo((x - (viewport - w) / 2f).roundToInt().coerceAtLeast(0))
        }
    }
    // 与上方搜索框同宽（对照 iOS V4FolderBar fillsWidth）：各项至少均分可用宽度，内容超出时仍横向滚动。
    BoxWithConstraints(
        modifier =
            modifier
                .fillMaxWidth(),
        contentAlignment = Alignment.TopCenter,
    ) {
        val innerWidth = maxWidth - 6.dp
        val perTab = if (tabs.isEmpty()) 0.dp else innerWidth / tabs.size
        Box(
            Modifier
                .fillMaxWidth()
                .height(40.dp)
                .v4Glass(RoundedCornerShape(20.dp), state = glassState)
                .onGloballyPositioned { viewport = it.size.width }
                .horizontalScroll(scroll)
                .padding(3.dp)
                .testTag("chat-folders"),
        ) {
            Box(
                Modifier
                    .layout { measurable, constraints ->
                        val b = pillBounds()
                        if (b == null) {
                            layout(0, 0) {}
                        } else {
                            val p = measurable.measure(androidx.compose.ui.unit.Constraints.fixed(b.second.roundToInt(), 34.dp.roundToPx()))
                            layout(p.width, p.height) { p.place(b.first.roundToInt(), 0) }
                        }
                    }
                    .background(colors.accentSoft, RoundedCornerShape(17.dp)),
            )
            Row(
                modifier = Modifier.widthIn(min = innerWidth),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceEvenly,
            ) {
                tabs.forEachIndexed { index, tab ->
                    val on = tab.key == selectedKey
                    // 文字色随位置按比例在激活色与未激活色之间渐变。
                    val textColor = v4MixColor(colors.accent, colors.textSecondary, v4ActiveWeight(position.value, index))
                    val count = badgeCount(tab)
                    Row(
                        modifier = Modifier
                            .height(34.dp)
                            .widthIn(min = perTab)
                            .onGloballyPositioned { bounds[tab.key] = it.positionInParent().x to it.size.width.toFloat() }
                            .semantics { selected = on }
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Tab) { onSelect(tab) }
                            .padding(horizontal = 12.dp)
                            .testTag("chat-folder-${tab.key}"),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(5.dp, Alignment.CenterHorizontally),
                    ) {
                        Text(
                            tab.serverLabel ?: appString(tab.builtIn!!.labelRes),
                            style = V4Theme.typography.md.copy(fontWeight = if (on) FontWeight.SemiBold else FontWeight.Medium),
                            color = textColor,
                            maxLines = 1,
                        )
                        if (count > 0) {
                            V4Badge(
                                text = if (count > 99) "99+" else count.toString(),
                                small = true,
                                muted = !on,
                                modifier = Modifier.testTag("chat-folder-badge-${tab.key}"),
                            )
                        }
                    }
                }
            }
        }
    }
}

/** “已归档”入口行（原型 `.archive-row`）：灰底，头像位为归档图标，摘要为已归档会话名，右侧灰色未读数。 */
@Composable
private fun V4ArchiveEntryRow(archived: List<ChatSummary>, remarks: Map<String, String>, onOpen: () -> Unit) {
    val colors = V4Theme.colors
    val savedTitle = appString(R.string.favorite_chat)
    val names = archived.joinToString(", ") { v4ChatRowState(it, "", remarks, savedTitle, "").title }
    val unread = archived.sumOf { it.unreadCount }
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(colors.bgSecondary)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onOpen)
            .padding(start = 10.dp, end = 14.dp, top = 6.dp, bottom = 6.dp)
            .testTag("chat-archive-entry"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        Box(Modifier.size(54.dp).background(colors.badgeMuted, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(R.drawable.v4_ic_archive, contentDescription = null, tint = Color.White)
        }
        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(3.dp)) {
            Text(appString(R.string.v4_chat_archived), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.textSecondary, maxLines = 1)
            Text(names, style = V4Theme.typography.md, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
        if (unread > 0) V4Badge(v4UnreadBadgeText(unread), muted = true)
    }
}

/**
 * 会话行（原型 `.chat-row`，移动端 `.mobile-list .chat-row`）：左右内边距 10 / 14、上下 6，头像 54，间距 10；
 * 右侧两行：名称（600）+ 静音图标 / 发送状态 + 时间；预览 + 角标。分隔线画在文字区底部（从头像右侧开始）。
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
internal fun V4ChatRow(
    chat: ChatSummary,
    state: V4ChatRowState,
    timeText: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    online: Boolean,
    divider: Boolean,
    selecting: Boolean,
    selected: Boolean,
    onClick: () -> Unit,
    onLongClick: () -> Unit,
) {
    val colors = V4Theme.colors
    // 024 FR-006：“@”标记的无障碍标签用本地化的“有人 @ 你”。
    val mentionDescription = appString(R.string.v4_chat_row_mention)
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val background =
        when {
            selecting && selected -> colors.accentSoft.compositeOver(colors.bg)
            pressed -> colors.bgHover.compositeOver(colors.bg)
            else -> colors.bg
        }
    val separator = colors.separator
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .background(background)
            .combinedClickable(interactionSource = interaction, indication = null, role = Role.Button, onClick = onClick, onLongClick = onLongClick)
            .padding(start = 10.dp, end = 14.dp)
            .testTag("chat-row-${chat.roomId}"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (selecting) {
            V4Check(selected, modifier = Modifier.padding(start = 6.dp, end = 12.dp).testTag("chat-select-${chat.roomId}"))
        }
        val isRoom = chat.roomType != ChatRoomType.Direct
        V4CachedAvatar(
            kind = if (isRoom) CachedAvatarKind.Room else CachedAvatarKind.User,
            entityId = if (isRoom) chat.roomId else chat.friendUserId,
            objectKey = chat.avatarObjectKey,
            avatarUrl = chat.avatarUrl,
            name = state.title,
            token = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            size = 54.dp,
            online = online,
            saved = state.isSaved,
            modifier = Modifier.padding(vertical = 6.dp).testTag("chat-avatar-${chat.roomId}"),
        )
        Spacer(Modifier.width(10.dp))
        Column(
            modifier = Modifier
                .weight(1f)
                .drawBehind {
                    if (divider) drawLine(separator, Offset(0f, size.height - 0.5.dp.toPx()), Offset(size.width, size.height - 0.5.dp.toPx()), 1.dp.toPx())
                }
                .padding(top = 10.dp, bottom = 14.dp),
            verticalArrangement = Arrangement.spacedBy(3.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Row(Modifier.weight(1f), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    Text(
                        state.title,
                        style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                        color = colors.text,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (state.muted) {
                        V4Icon(
                            R.drawable.v4_ic_mute,
                            contentDescription = appString(R.string.mute_notifications),
                            size = 16.dp,
                            tint = colors.textTertiary,
                            modifier = Modifier.testTag("chat-muted-${chat.roomId}"),
                        )
                    } else if (state.mentionsOnly) {
                        V4Icon(
                            R.drawable.v4_ic_at,
                            contentDescription = appString(R.string.conversation_mentions_only),
                            size = 16.dp,
                            tint = colors.textTertiary,
                            modifier = Modifier.testTag("chat-mentions-only-${chat.roomId}"),
                        )
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(2.dp)) {
                    if (state.outgoing) {
                        // 原型 `statusIcon`：已读双勾 `checks`、已发送单勾 `check`，会话行均为 success 色。
                        V4Icon(
                            if (state.outgoingRead) R.drawable.v4_ic_checks else R.drawable.v4_ic_check,
                            contentDescription = appString(if (state.outgoingRead) R.string.v4_chat_row_read else R.string.v4_chat_row_sent),
                            size = 16.dp,
                            tint = colors.success,
                            modifier = Modifier.testTag(if (state.outgoingRead) "chat-read-${chat.roomId}" else "chat-sent-${chat.roomId}"),
                        )
                    }
                    Text(timeText, style = V4Theme.typography.xs, color = colors.textSecondary, maxLines = 1)
                }
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                V4RowPreview(state, Modifier.weight(1f))
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    if (state.mention) {
                        Box(
                            Modifier
                                .size(V4Theme.dimens.badge)
                                .background(colors.accent, CircleShape)
                                .testTag("chat-mention-all-tag-${chat.roomId}")
                                .semantics { contentDescription = mentionDescription },
                            contentAlignment = Alignment.Center,
                        ) {
                            V4Icon(R.drawable.v4_ic_at, contentDescription = null, size = 15.dp, tint = Color.White)
                        }
                    }
                    when (val badge = state.badge) {
                        is V4RowBadge.Count -> V4Badge(badge.text, muted = badge.muted, modifier = Modifier.testTag("unread-badge-${chat.roomId}"))
                        is V4RowBadge.Marked ->
                            Box(
                                Modifier
                                    .size(V4Theme.dimens.badge)
                                    .background(if (badge.muted) colors.badgeMuted else colors.accent, CircleShape)
                                    .testTag("marked-unread-${chat.roomId}"),
                            )
                        V4RowBadge.None ->
                            if (state.showPin) {
                                V4Icon(
                                    R.drawable.v4_ic_pin,
                                    contentDescription = appString(R.string.conversation_pinned),
                                    size = 16.dp,
                                    tint = colors.textTertiary,
                                    modifier = Modifier.testTag("chat-pinned-${chat.roomId}"),
                                )
                            }
                    }
                }
            }
        }
    }
}

/** 预览行：发送者前缀（正文色）+ 类型图标（主色）+ 摘要（次要色），单行省略。 */
@Composable
private fun V4RowPreview(state: V4ChatRowState, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val icon = state.previewKind.iconRes
    val text =
        buildAnnotatedString {
            state.senderPrefix?.let { withStyle(SpanStyle(color = colors.text)) { append("$it: ") } }
            if (icon != null) appendInlineContent("kind", "[*]")
            append(state.previewText)
        }
    val inline =
        if (icon != null) {
            mapOf(
                "kind" to InlineTextContent(Placeholder(20.sp, 16.sp, PlaceholderVerticalAlign.TextCenter)) {
                    V4Icon(icon, contentDescription = null, size = 16.dp, tint = colors.accent)
                },
            )
        } else {
            emptyMap()
        }
    // 摘要里的自绘基础表情内联为静态图（FR-013）。
    val (previewText, previewEmoji) = rememberV4InlineEmojiText(text)
    Text(
        previewText,
        inlineContent = inline + previewEmoji,
        style = V4Theme.typography.md.copy(lineHeight = 20.sp),
        color = colors.textSecondary,
        maxLines = 1,
        overflow = TextOverflow.Ellipsis,
        modifier = modifier,
    )
}

/**
 * 已归档（原型 `archive`）：说明条 + 已归档会话行；长按取消归档 / 删除，点击打开会话。
 * 列表来自服务端 `GET /chats/archived`（019，跨设备一致），旧服务端退回本机保留的归档记录。
 */
@Composable
fun V4ArchivedChatsScreen(
    viewModel: ChatListViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpenChat: (ChatSummary) -> Unit,
    onBack: () -> Unit,
) {
    val colors = V4Theme.colors
    LaunchedEffect(Unit) { viewModel.refreshArchivedChats() }
    val archived by viewModel.archivedChats.collectAsStateWithLifecycle()
    val markUnreadSupported by viewModel.markUnreadSupported.collectAsStateWithLifecycle()
    val notice by viewModel.notice.collectAsStateWithLifecycle()
    val errorMessage by viewModel.errorMessage.collectAsStateWithLifecycle()
    val remarks by FriendRemarks.flow.collectAsStateWithLifecycle()
    var menuChat by remember { mutableStateOf<ChatSummary?>(null) }
    var pendingDelete by remember { mutableStateOf<ChatSummary?>(null) }
    val toast = rememberV4ToastState()
    val noticeText = notice?.let { appString(it.messageRes) }
    LaunchedEffect(notice) {
        if (noticeText != null) {
            toast.show(noticeText)
            viewModel.consumeNotice()
        }
    }
    val errorText = errorMessage?.localizedText()
    LaunchedEffect(errorMessage) { if (errorText != null) toast.show(errorText) }
    val savedTitle = appString(R.string.favorite_chat)
    val emptyPreview = appString(R.string.no_messages)
    val yesterday = appString(R.string.yesterday)
    val locale = Locale.forLanguageTag(LocalAppLanguage.current.languageTag)
    val now = remember(archived) { Instant.now() }
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.bg).testTag("chat-archive")) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = appString(R.string.v4_chat_archived),
                    navigation = { V4BackButton(onClick = onBack, modifier = Modifier.testTag("chat-archive-back")) },
                )
                if (archived.isEmpty()) {
                    Box(Modifier.fillMaxSize().navigationBarsPadding(), contentAlignment = Alignment.Center) {
                        V4EmptyState(
                            title = appString(R.string.v4_chat_archive_empty_title),
                            text = appString(R.string.v4_chat_archive_empty_text),
                            icon = R.drawable.v4_ic_archive,
                            actionLabel = appString(R.string.v4_chat_back_to_chats),
                            onAction = onBack,
                            modifier = Modifier.testTag("chat-archive-empty"),
                        )
                    }
                } else {
                    Row(
                        Modifier.fillMaxWidth().background(colors.bgSecondary).padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 10.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        V4Icon(R.drawable.v4_ic_info, contentDescription = null, size = V4Theme.dimens.iconSm, tint = colors.textTertiary)
                        Text(appString(R.string.v4_chat_archived_tip), style = V4Theme.typography.xs.copy(lineHeight = 18.sp), color = colors.textSecondary)
                    }
                    LazyColumn(Modifier.fillMaxSize().navigationBarsPadding()) {
                        items(archived, key = { it.roomId }) { chat ->
                            val state = v4ChatRowState(chat, "", remarks, savedTitle, localizeChatPreview(chat.lastMessagePreview).orEmpty().ifBlank { emptyPreview })
                            V4ChatRow(
                                chat = chat,
                                state = state.copy(outgoing = false, showPin = false),
                                timeText = v4ChatRowTime(chat.updatedAt, now, yesterday, locale),
                                accessToken = accessToken,
                                avatarCacheRepository = avatarCacheRepository,
                                online = false,
                                divider = chat.roomId != archived.last().roomId,
                                selecting = false,
                                selected = false,
                                onClick = { onOpenChat(chat.copy(title = state.title)) },
                                onLongClick = { menuChat = chat },
                            )
                        }
                    }
                }
            }
            V4ToastHost(toast)
        }
        menuChat?.let { chat ->
            V4ChatMenuOverlay(
                chat = chat,
                title = chat.title,
                actions = v4ChatMenuActions(chat, archived = true, markUnreadSupported = markUnreadSupported),
                onAction = { action ->
                    when (action) {
                        V4ChatMenuAction.Unarchive -> viewModel.unarchiveChat(chat)
                        V4ChatMenuAction.MarkRead -> viewModel.markArchivedChatRead(chat)
                        V4ChatMenuAction.MarkUnread -> viewModel.markArchivedChatUnread(chat)
                        else -> pendingDelete = chat
                    }
                },
                onDismissed = { menuChat = null },
            )
        }
        pendingDelete?.let { chat ->
            V4DeleteChatsOverlay(
                // 已归档会话：私聊与群聊都只删自己这边（不退群、不为对方删除）。
                pending = listOf(chat),
                onConfirm = { viewModel.deleteChats(listOf(chat), leaveGroups = false) },
                onDismissed = { pendingDelete = null },
                allowForPeer = false,
                leaveGroup = false,
            )
        }
    }
}
