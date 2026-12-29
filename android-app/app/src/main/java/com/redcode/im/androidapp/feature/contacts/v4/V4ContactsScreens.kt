package com.redcode.im.androidapp.feature.contacts.v4

import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown

import com.redcode.im.androidapp.feature.roomprofile.V4RoomMuteSheet
import com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSheets
import com.redcode.im.androidapp.data.chat.isEffectivelyMuted
import android.content.ClipData
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.gestures.detectVerticalDragGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.InlineTextContent
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.ClipEntry
import androidx.compose.ui.platform.LocalClipboard
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.core.model.BlockedUser
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.ContactRelation
import com.redcode.im.androidapp.core.model.FriendRequest
import com.redcode.im.androidapp.core.model.FriendRequestStatus
import com.redcode.im.androidapp.core.model.resolveContactRelation
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.data.presence.UserPresence
import com.redcode.im.androidapp.feature.contacts.ContactReportScreen
import com.redcode.im.androidapp.feature.contacts.ContactsViewModel
import com.redcode.im.androidapp.feature.contacts.FRIEND_REQUEST_MESSAGE_LIMIT
import com.redcode.im.androidapp.feature.contacts.FriendRequestTab
import com.redcode.im.androidapp.feature.contacts.NameLatinizer
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.components.RedCodeSubpageHost
import com.redcode.im.androidapp.ui.components.SubpageRoute
import com.redcode.im.androidapp.ui.components.payloadAs
import com.redcode.im.androidapp.ui.components.presenceSubtitle
import com.redcode.im.androidapp.ui.components.presenceSubtitleText
import com.redcode.im.androidapp.ui.components.rememberTickingNow
import com.redcode.im.androidapp.ui.i18n.appPlural
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Badge
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4EmptyState
import com.redcode.im.androidapp.ui.v4.V4ErrorState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4Loading
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTone
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4SearchField
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState
import com.redcode.im.androidapp.ui.v4.shell.LocalV4ShellInsets
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome
import com.redcode.im.androidapp.ui.v4.v4BadgeText
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import kotlinx.coroutines.launch

// v4 联系人模块（011 T028 Android，原型 `ui-v4/mobile/pages/contacts.js`）：只重写视图层，
// 复用 ContactsViewModel / BlockedUsersViewModel / ReportViewModel 与现有接口。

private enum class V4ContactsPage { Directory, AddFriend, Requests, Profile, Blocked, Report }

/** 当前页对应的顶栏底色（交给外壳决定状态栏颜色）；Tab 根页返回 null（011 T031 起举报页也是 v4 分组底色）。 */
private fun V4ContactsPage.topBarStyle(): V4TopBarStyle? =
    when (this) {
        V4ContactsPage.Directory -> null
        else -> V4TopBarStyle.Grouped
    }

/**
 * 联系人 Tab 及其子页：添加好友、好友申请、资料（含备注）、黑名单、举报（沿用 v3）。
 * [onSubpageStyleChanged] 报告当前 v4 子页的顶栏底色（null = Tab 根页或 v3 子页）。
 */
@Composable
fun V4ContactsScreen(
    viewModel: ContactsViewModel,
    blockedViewModel: BlockedUsersViewModel,
    reportViewModel: ReportViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    currentUserId: String,
    currentAccount: String,
    phoneRule: AccountPhoneRule?,
    presenceByUser: Map<String, UserPresence>,
    onOpenGroups: () -> Unit,
    onOpenScan: () -> Unit,
    onOpenMyQr: () -> Unit,
    onSubpageChanged: (Boolean) -> Unit,
    onSubpageStyleChanged: (V4TopBarStyle?) -> Unit,
    /** 打开私聊；`search = true` 时进入会话内搜索。 */
    onOpenPrivateChat: (contact: Contact, roomId: String, search: Boolean) -> Unit,
    directChatFor: (userId: String) -> ChatSummary?,
    onToggleMute: (ChatSummary) -> Unit,
    directoryTopBar: @Composable () -> Unit,
    active: Boolean = true,
    backEnabled: Boolean = active,
    groupInvitationCount: Int = 0,
    /** 外部（“+”菜单“添加好友”）每递增一次就打开一次添加好友页。 */
    addFriendRequest: Int = 0,
) {
    val shellInsets = LocalV4ShellInsets.current
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    var page by remember { mutableStateOf(V4ContactsPage.Directory) }
    var selected by remember { mutableStateOf<Contact?>(null) }
    var profileReturn by remember { mutableStateOf(V4ContactsPage.Directory) }
    var query by rememberSaveable { mutableStateOf("") }

    fun openProfile(contact: Contact, from: V4ContactsPage) {
        selected = contact
        profileReturn = from
        page = V4ContactsPage.Profile
    }

    BackHandler(enabled = active && backEnabled && page != V4ContactsPage.Directory) {
        page =
            when (page) {
                V4ContactsPage.Report -> {
                    reportViewModel.reset()
                    V4ContactsPage.Profile
                }
                V4ContactsPage.Profile -> profileReturn
                else -> V4ContactsPage.Directory
            }
    }
    LaunchedEffect(addFriendRequest) { if (addFriendRequest > 0) page = V4ContactsPage.AddFriend }
    LaunchedEffect(active) {
        if (!active && page != V4ContactsPage.Directory) {
            page = V4ContactsPage.Directory
            selected = null
            reportViewModel.reset()
        }
    }
    LaunchedEffect(page) {
        onSubpageChanged(page != V4ContactsPage.Directory)
        onSubpageStyleChanged(page.topBarStyle())
        if (page == V4ContactsPage.Requests) {
            viewModel.onRequestsPageShown()
            viewModel.refreshRequests()
        }
        if (page == V4ContactsPage.Blocked || page == V4ContactsPage.Directory) blockedViewModel.refresh()
    }
    DisposableEffect(Unit) {
        onDispose {
            onSubpageChanged(false)
            onSubpageStyleChanged(null)
        }
    }

    val route =
        SubpageRoute(
            token = "v4-contacts:${page.name}:${if (page == V4ContactsPage.Profile || page == V4ContactsPage.Report) selected?.userId else ""}",
            depth =
                when (page) {
                    V4ContactsPage.Directory -> 0
                    V4ContactsPage.Profile -> if (profileReturn == V4ContactsPage.Directory) 1 else 2
                    V4ContactsPage.Report -> 3
                    else -> 1
                },
            payload = page to selected,
        )
    RedCodeSubpageHost(
        route = route,
        modifier = Modifier.fillMaxSize(),
        contentModifier = { Modifier },
    ) { r ->
        val (target, contact) = r.payloadAs<Pair<V4ContactsPage, Contact?>>() ?: (V4ContactsPage.Directory to null)
        when (target) {
            V4ContactsPage.Directory ->
                V4ContactsDirectory(
                    contacts = uiState.contacts,
                    query = query,
                    onQueryChange = { query = it },
                    pendingRequests = v4PendingIncomingCount(uiState.incomingRequests),
                    groupInvitationCount = groupInvitationCount,
                    blockedCount = blockedViewModel.uiState.collectAsStateWithLifecycle().value.users.size,
                    isLoading = uiState.isRefreshing && uiState.contacts.isEmpty(),
                    error = uiState.errorMessage.takeIf { uiState.contacts.isEmpty() },
                    onRetry = viewModel::refresh,
                    presenceByUser = presenceByUser,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onAddFriend = { page = V4ContactsPage.AddFriend },
                    onOpenRequests = { page = V4ContactsPage.Requests },
                    onOpenGroups = onOpenGroups,
                    onOpenBlocked = { page = V4ContactsPage.Blocked },
                    onOpenContact = { openProfile(it, V4ContactsPage.Directory) },
                    topBar = directoryTopBar,
                    bottomInset = shellInsets.tabContentBottom,
                )
            V4ContactsPage.AddFriend ->
                V4AddFriendScreen(
                    viewModel = viewModel,
                    currentUserId = currentUserId,
                    currentAccount = currentAccount,
                    phoneRule = phoneRule,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onBack = { page = V4ContactsPage.Directory },
                    onOpenProfile = { openProfile(it, V4ContactsPage.AddFriend) },
                    onOpenChat = { c -> viewModel.openPrivateChat(c) { roomId -> page = V4ContactsPage.Directory; onOpenPrivateChat(c, roomId, false) } },
                    onOpenScan = onOpenScan,
                    onOpenMyQr = onOpenMyQr,
                )
            V4ContactsPage.Requests ->
                V4FriendRequestsScreen(
                    viewModel = viewModel,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onBack = { page = V4ContactsPage.Directory },
                    onAddFriend = { page = V4ContactsPage.AddFriend },
                    onOpenProfile = { openProfile(it, V4ContactsPage.Requests) },
                )
            V4ContactsPage.Blocked ->
                V4BlockedScreen(
                    viewModel = blockedViewModel,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onBack = { page = V4ContactsPage.Directory },
                    onOpenProfile = { openProfile(it.toContact(), V4ContactsPage.Blocked) },
                )
            V4ContactsPage.Profile ->
                contact?.let { c ->
                    V4UserProfileFlow(
                        contact = c,
                        viewModel = viewModel,
                        blockedViewModel = blockedViewModel,
                        accessToken = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        currentUserId = currentUserId,
                        presence = presenceByUser[c.userId],
                        directChat = directChatFor(c.userId),
                        onBack = { page = profileReturn },
                        onOpenPrivateChat = { updated, search ->
                            viewModel.openPrivateChat(updated) { roomId ->
                                page = V4ContactsPage.Directory
                                selected = null
                                onOpenPrivateChat(updated, roomId, search)
                            }
                        },
                        onToggleMute = onToggleMute,
                        onOpenReport = { updated ->
                            reportViewModel.reset()
                            selected = updated
                            page = V4ContactsPage.Report
                        },
                        onDeleted = {
                            selected = null
                            page = V4ContactsPage.Directory
                        },
                        onContactUpdated = { selected = it },
                    )
                }
            V4ContactsPage.Report ->
                contact?.let { c ->
                    ContactReportScreen(
                        contact = c,
                        viewModel = reportViewModel,
                        accessToken = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        onBack = {
                            reportViewModel.reset()
                            page = V4ContactsPage.Profile
                        },
                    )
                }
        }
    }
}

internal fun BlockedUser.toContact(): Contact =
    Contact(
        userId = userId,
        accountName = username,
        displayName = displayName,
        avatarUrl = avatarUrl,
        avatarObjectKey = null,
        signature = signature,
        nickname = nickname,
    )

private fun FriendRequest.counterpartyContact(): Contact =
    Contact(
        userId = counterpartyUserId,
        accountName = counterpartyAccountName.orEmpty(),
        displayName = counterpartyDisplayName,
        avatarUrl = counterpartyAvatarUrl,
        avatarObjectKey = counterpartyAvatarObjectKey,
        signature = counterpartySignature,
    )

// region 联系人目录

@Composable
private fun V4ContactsDirectory(
    contacts: List<Contact>,
    query: String,
    onQueryChange: (String) -> Unit,
    pendingRequests: Int,
    groupInvitationCount: Int,
    blockedCount: Int,
    isLoading: Boolean,
    error: String?,
    onRetry: () -> Unit,
    presenceByUser: Map<String, UserPresence>,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onAddFriend: () -> Unit,
    onOpenRequests: () -> Unit,
    onOpenGroups: () -> Unit,
    onOpenBlocked: () -> Unit,
    onOpenContact: (Contact) -> Unit,
    topBar: @Composable () -> Unit,
    bottomInset: androidx.compose.ui.unit.Dp,
) {
    val colors = V4Theme.colors
    val directory = remember(contacts, query) { v4ContactDirectory(contacts, query, NameLatinizer.Icu) }
    val listState = rememberLazyListState()
    val scope = rememberCoroutineScope()
    val now = rememberTickingNow()
    // 列表项下标：0 搜索框、1 入口卡片，之后每组“字母头 + 联系人”。
    val headerIndex =
        remember(directory) {
            var cursor = 2
            directory.sections.associate { section ->
                val at = cursor
                cursor += 1 + section.contacts.size
                section.letter to at
            }
        }
    var bubble by remember { mutableStateOf<String?>(null) }
    V4ShellChrome {
        Column(Modifier.fillMaxSize().background(colors.bg).testTag("contacts-screen")) {
            topBar()
            Box(Modifier.weight(1f)) {
                LazyColumn(Modifier.fillMaxSize().testTag("contacts-list"), state = listState, contentPadding = PaddingValues(bottom = bottomInset)) {
                    item(key = "search") {
                        V4SearchField(
                            value = query,
                            onValueChange = onQueryChange,
                            placeholder = appString(R.string.v4_ct_search_hint),
                            modifier = Modifier.padding(start = 16.dp, end = 16.dp, bottom = 8.dp).testTag("contacts-search"),
                        )
                    }
                    if (directory.isSearching) {
                        val hits = directory.searchResults.orEmpty()
                        if (hits.isEmpty()) {
                            item(key = "no-match") {
                                V4EmptyState(
                                    title = appString(R.string.no_matching_contacts),
                                    text = appString(R.string.v4_ct_no_match_text),
                                    icon = R.drawable.v4_ic_search,
                                    actionLabel = appString(R.string.add_friend),
                                    onAction = onAddFriend,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("contacts-no-match"),
                                )
                            }
                        } else {
                            item(key = "hits-title") { V4LetterHeader(appString(R.string.v4_ct_search_results, hits.size)) }
                            items(hits, key = { "hit-${it.userId}" }) { contact ->
                                V4ContactRow(contact, presenceByUser[contact.userId], now, contact.userId != hits.first().userId, accessToken, avatarCacheRepository) { onOpenContact(contact) }
                            }
                        }
                        return@LazyColumn
                    }
                    item(key = "entries") {
                        Column(Modifier.padding(bottom = 4.dp)) {
                            V4SettingsRow(R.drawable.v4_ic_user_plus, V4IconTint.Blue, appString(R.string.add_friend), trailing = null, onClick = onAddFriend, modifier = Modifier.testTag("contacts-add-friend-row"))
                            V4SettingsRow(
                                R.drawable.v4_ic_ct_user_check,
                                V4IconTint.Orange,
                                appString(R.string.v4_ct_friend_requests),
                                divider = true,
                                trailing = if (pendingRequests > 0) V4RowTrailing.Badge(v4BadgeText(pendingRequests)) else V4RowTrailing.Chevron,
                                onClick = onOpenRequests,
                                modifier = Modifier.testTag("contacts-requests"),
                            )
                            V4SettingsRow(
                                R.drawable.v4_ic_users,
                                V4IconTint.Green,
                                appString(R.string.v4_ct_my_groups),
                                divider = true,
                                trailing = if (groupInvitationCount > 0) V4RowTrailing.Badge(v4BadgeText(groupInvitationCount)) else V4RowTrailing.Chevron,
                                onClick = onOpenGroups,
                                modifier = Modifier.testTag("contacts-groups"),
                            )
                            V4SettingsRow(
                                R.drawable.v4_ic_ct_block,
                                V4IconTint.Gray,
                                appString(R.string.v4_ct_blocked),
                                divider = true,
                                trailing = if (blockedCount > 0) V4RowTrailing.Value(blockedCount.toString(), chevron = true) else V4RowTrailing.Chevron,
                                onClick = onOpenBlocked,
                                modifier = Modifier.testTag("contacts-blocked"),
                            )
                        }
                    }
                    when {
                        isLoading -> item(key = "loading") { V4Loading(Modifier.padding(top = 24.dp).testTag("contacts-loading")) }
                        error != null ->
                            item(key = "error") {
                                V4ErrorState(
                                    title = error,
                                    actionLabel = appString(R.string.retry),
                                    onRetry = onRetry,
                                    modifier = Modifier.fillMaxWidth().padding(top = 24.dp).testTag("contacts-error"),
                                )
                            }
                        directory.sections.isEmpty() ->
                            item(key = "empty") {
                                V4EmptyState(
                                    title = appString(R.string.v4_ct_empty_title),
                                    text = appString(R.string.v4_ct_empty_text),
                                    icon = R.drawable.v4_ic_user,
                                    actionLabel = appString(R.string.add_friend),
                                    onAction = onAddFriend,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("contacts-empty"),
                                )
                            }
                        else -> {
                            directory.sections.forEach { section ->
                                item(key = "letter-${section.letter}") { V4LetterHeader(section.letter) }
                                items(section.contacts, key = { "contact-${it.userId}" }) { contact ->
                                    V4ContactRow(
                                        contact,
                                        presenceByUser[contact.userId],
                                        now,
                                        contact.userId != section.contacts.first().userId,
                                        accessToken,
                                        avatarCacheRepository,
                                    ) { onOpenContact(contact) }
                                }
                            }
                            item(key = "total") {
                                Text(
                                    appPlural(R.plurals.v4_t052_pl_contacts, directory.total, directory.total),
                                    style = V4Theme.typography.sm,
                                    color = colors.textSecondary,
                                    textAlign = TextAlign.Center,
                                    modifier = Modifier.fillMaxWidth().padding(vertical = 14.dp).testTag("contacts-total"),
                                )
                            }
                        }
                    }
                }
                if (!directory.isSearching && directory.sections.isNotEmpty()) {
                    V4IndexBar(
                        entries = directory.index,
                        onPick = { letter ->
                            val available = directory.sections.map { it.letter }
                            com.redcode.im.androidapp.feature.contacts.resolveIndexTarget(letter, available)?.let { target ->
                                bubble = target
                                headerIndex[target]?.let { scope.launch { listState.scrollToItem(it) } }
                            }
                        },
                        onRelease = { bubble = null },
                        // 索引条放在入口卡片下方的列表区内垂直居中（原型按列表可视区居中），不压住入口行的箭头。
                        modifier = Modifier.align(Alignment.CenterEnd).padding(top = 250.dp, bottom = bottomInset),
                    )
                    bubble?.let { letter ->
                        Box(
                            Modifier
                                .align(Alignment.Center)
                                .size(64.dp)
                                .background(colors.accent, CircleShape),
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(letter, style = V4Theme.typography.xxl.copy(fontWeight = FontWeight.SemiBold), color = Color.White)
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun V4LetterHeader(text: String) {
    val colors = V4Theme.colors
    Text(
        text,
        style = V4Theme.typography.sectionTitle,
        color = colors.textSecondary,
        modifier = Modifier
            .fillMaxWidth()
            .background(colors.bgSecondary)
            .padding(horizontal = 16.dp, vertical = 4.dp),
    )
}

/** 联系人行（原型 `.cell.member.ct-row`）：头像 42 + 在线点；备注优先，原昵称灰色跟在后面；副标题为在线状态。 */
@Composable
private fun V4ContactRow(
    contact: Contact,
    presence: UserPresence?,
    now: Instant,
    divider: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onClick: () -> Unit,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val main = contact.v4MainName
    val original = contact.v4OriginalName
    val status = presenceSubtitle(presence, now)
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 56.dp)
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4TopDivider(divider, colors.separator, 68.dp)
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 7.dp)
            .testTag("contact-row-${contact.userId}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(
            kind = CachedAvatarKind.User,
            entityId = contact.userId,
            objectKey = contact.avatarObjectKey,
            avatarUrl = contact.avatarUrl,
            name = main,
            token = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            size = 42.dp,
            online = presence?.online == true,
        )
        Column(Modifier.weight(1f)) {
            Text(
                buildAnnotatedString {
                    append(main)
                    if (original != null) withStyle(SpanStyle(color = colors.textSecondary, fontWeight = FontWeight.Normal, fontSize = 13.sp)) { append("  $original") }
                },
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (status != null) {
                Text(
                    presenceSubtitleText(status),
                    style = V4Theme.typography.sm,
                    color = if (status.isOnline) colors.accent else colors.textSecondary,
                    maxLines = 1,
                    modifier = Modifier.testTag("contact-presence-${contact.userId}"),
                )
            }
        }
    }
}

/** 字母索引条（原型 `.ct-index`）：点按 / 拖动跳到对应分组，没有联系人的字母灰色。 */
@Composable
private fun V4IndexBar(
    entries: List<V4IndexEntry>,
    onPick: (String) -> Unit,
    onRelease: () -> Unit,
    modifier: Modifier = Modifier,
) {
    if (entries.isEmpty()) return
    val colors = V4Theme.colors
    var height by remember { mutableStateOf(1) }
    val latestEntries by androidx.compose.runtime.rememberUpdatedState(entries)
    val latestOnPick by androidx.compose.runtime.rememberUpdatedState(onPick)
    val latestOnRelease by androidx.compose.runtime.rememberUpdatedState(onRelease)
    fun letterAt(y: Float): String {
        val list = latestEntries
        val i = ((y / height) * list.size).toInt().coerceIn(0, list.lastIndex)
        return list[i].letter
    }
    Column(
        modifier
            .padding(end = 2.dp)
            .width(20.dp)
            .onSizeChanged { height = it.height.coerceAtLeast(1) }
            // 合并点击与竖向拖动为单个手势，避免双 pointerInput 竞态导致放大字母气泡闪烁或漏消费位移。
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    down.consume()
                    latestOnPick(letterAt(down.position.y))
                    try {
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!change.pressed) {
                                change.consume()
                                break
                            }
                            change.consume()
                            latestOnPick(letterAt(change.position.y))
                        }
                    } finally {
                        latestOnRelease()
                    }
                }
            }
            .testTag("contacts-index-bar"),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        entries.forEach { entry ->
            Text(
                entry.letter,
                style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold, fontSize = 11.sp, lineHeight = 15.sp),
                color = if (entry.enabled) colors.accent else colors.textTertiary,
            )
        }
    }
}

// endregion

// region 好友申请

@Composable
internal fun V4FriendRequestsScreen(
    viewModel: ContactsViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onAddFriend: () -> Unit,
    onOpenProfile: (Contact) -> Unit,
) {
    val colors = V4Theme.colors
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val incoming = uiState.requestTab == FriendRequestTab.Incoming
    val rows = v4RequestRows(if (incoming) uiState.incomingRequests else uiState.outgoingRequests, incoming, uiState.canWithdrawRequests)
    val pending = v4PendingIncomingCount(uiState.incomingRequests)
    val toast = rememberV4ToastState()
    val now = rememberTickingNow(60_000)
    // 每次刷新（每分钟）重新取系统时区：页面打开期间改了时区，下一次刷新即按新时区分组（T038 审查第 3 条）。
    val zone = remember(now) { ZoneId.systemDefault() }
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("friend-requests-screen")) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = appString(R.string.v4_ct_friend_requests),
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag("friend-requests-back")) },
                    actions = { V4RoundButton(onClick = onAddFriend, icon = R.drawable.v4_ic_user_plus, contentDescription = appString(R.string.add_friend)) },
                )
                LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 40.dp)) {
                    item(key = "seg") {
                        V4SegmentedControl(
                            items = listOf(
                                V4SegmentItem(appString(R.string.v4_ct_req_in), badge = pending.takeIf { it > 0 }?.let(::v4BadgeText)),
                                V4SegmentItem(appString(R.string.v4_ct_req_out)),
                            ),
                            selectedIndex = if (incoming) 0 else 1,
                            onSelect = { viewModel.selectRequestTab(if (it == 0) FriendRequestTab.Incoming else FriendRequestTab.Outgoing) },
                            modifier = Modifier.padding(horizontal = 16.dp, vertical = 8.dp).testTag("friend-requests-tabs"),
                        )
                    }
                    uiState.requestsError?.let { message ->
                        item(key = "error") {
                            Text(message, style = V4Theme.typography.sm, color = colors.danger, modifier = Modifier.padding(horizontal = 32.dp, vertical = 6.dp).testTag("friend-requests-error"))
                        }
                    }
                    if (rows.isEmpty()) {
                        item(key = "empty") {
                            if (uiState.isRefreshingRequests) {
                                V4Loading(Modifier.padding(top = 24.dp))
                            } else if (incoming) {
                                V4EmptyState(
                                    title = appString(R.string.request_empty_incoming),
                                    text = appString(R.string.request_empty_incoming_hint),
                                    icon = R.drawable.v4_ic_ct_user_check,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("friend-requests-empty"),
                                )
                            } else {
                                V4EmptyState(
                                    title = appString(R.string.request_empty_outgoing),
                                    text = appString(R.string.request_empty_outgoing_hint),
                                    icon = R.drawable.v4_ic_send,
                                    actionLabel = appString(R.string.add_friend),
                                    onAction = onAddFriend,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("friend-requests-empty"),
                                )
                            }
                        }
                    } else {
                        // 011 T038：待处理保持原分区；已处理按处理日期（本地）分组，组标题带当日通过人数。
                        val sections = v4RequestSections(rows, zone)
                        val today = now.atZone(zone).toLocalDate()
                        @Composable
                        fun RowsOf(list: List<V4RequestRow>) {
                            list.forEachIndexed { index, row ->
                                V4RequestRowView(
                                    row = row,
                                    now = now,
                                    zone = zone,
                                    divider = index > 0,
                                    submitting = row.request.id in uiState.submittingRequestIds,
                                    accessToken = accessToken,
                                    avatarCacheRepository = avatarCacheRepository,
                                    onOpen = { onOpenProfile(row.request.counterpartyContact()) },
                                    onRespond = { accept ->
                                        viewModel.respondRequest(row.request.id, accept) { ok ->
                                            if (ok && accept) toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_accepted_toast, row.request.counterpartyDisplayName))
                                        }
                                    },
                                    onWithdraw = { viewModel.withdrawRequest(row.request.id) },
                                )
                            }
                        }
                        if (sections.pending.isNotEmpty()) {
                            item(key = "list") {
                                V4Section(title = if (incoming && pending > 0) appString(R.string.v4_ct_req_pending_title) else null) {
                                    RowsOf(sections.pending)
                                }
                            }
                        }
                        sections.days.forEach { group ->
                            val dayKey = group.day?.toString() ?: "unknown"
                            item(key = "day-$dayKey") {
                                Column(Modifier.fillMaxWidth().testTag("friend-requests-day-$dayKey")) {
                                    if (group.day != null) V4RequestDayHeader(group, today, dayKey)
                                    V4Section {
                                        RowsOf(group.rows)
                                    }
                                }
                            }
                        }
                    }
                    item(key = "nav") { Box(Modifier.navigationBarsPadding()) }
                }
            }
            V4ToastHost(toast)
        }
    }
}

@Composable
private fun V4RequestDayHeader(group: V4RequestDayGroup, today: LocalDate, dayKey: String) {
    val colors = V4Theme.colors
    val day = group.day ?: return
    val label =
        when (val l = v4RequestDayLabel(day, today)) {
            V4RequestDayLabel.Today -> appString(R.string.today)
            V4RequestDayLabel.Yesterday -> appString(R.string.yesterday)
            is V4RequestDayLabel.ThisYear -> appString(R.string.v4_t038_day_date, l.month, l.day)
            is V4RequestDayLabel.WithYear -> appString(R.string.v4_t038_day_date_year, l.year, l.month, l.day)
        }
    // 当日通过 0 人时只显示日期。
    // 中日文“当日通过 N 人”，其他语言“标签: N”，与 iOS / macOS 同一措辞，无单复数问题（T038 审查第 5 条）。
    val count = group.acceptedIncoming.takeIf { it > 0 }?.let { appString(R.string.v4_t038_day_accepted, it) }
    Row(
        Modifier
            .fillMaxWidth()
            .padding(start = 32.dp, end = 32.dp, top = 14.dp, bottom = 6.dp)
            .semantics(mergeDescendants = true) { heading() }
            .testTag("friend-requests-day-header-$dayKey"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            label.uppercase(),
            style = V4Theme.typography.sectionTitle,
            color = colors.textSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f).testTag("friend-requests-day-label-$dayKey"),
        )
        if (count != null) {
            Text(
                count,
                style = V4Theme.typography.sectionTitle,
                color = colors.success,
                maxLines = 1,
                modifier = Modifier.padding(start = 8.dp).testTag("friend-requests-day-count-$dayKey"),
            )
        }
    }
}

@Composable
private fun V4RequestRowView(
    row: V4RequestRow,
    now: Instant,
    zone: ZoneId,
    divider: Boolean,
    submitting: Boolean,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpen: () -> Unit,
    onRespond: (Boolean) -> Unit,
    onWithdraw: () -> Unit,
) {
    val colors = V4Theme.colors
    val request = row.request
    // 待处理：收到时间；已处理：处理时间（011 T038）。两者同一格式，与 v3 / iOS / macOS 一致（审查第 4 条）。
    val time =
        when (val t = v4RequestRowTime(request, now, zone)) {
            is V4HandledTime.Today -> appString(R.string.v4_t038_handled_today, t.clock)
            is V4HandledTime.Yesterday -> appString(R.string.v4_t038_handled_yesterday, t.clock)
            is V4HandledTime.Text -> t.text
            null -> ""
        }
    Row(
        Modifier
            .fillMaxWidth()
            .heightIn(min = 64.dp)
            .v4TopDivider(divider, colors.separator, 72.dp)
            .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onOpen)
            .padding(horizontal = 14.dp, vertical = 9.dp)
            .testTag("friend-request-${request.id}"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        V4CachedAvatar(
            kind = CachedAvatarKind.User,
            entityId = request.counterpartyUserId,
            objectKey = request.counterpartyAvatarObjectKey,
            name = request.counterpartyDisplayName,
            token = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            size = 46.dp,
        )
        Column(Modifier.weight(1f)) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                Text(
                    request.counterpartyDisplayName,
                    style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false),
                )
                if (time.isNotEmpty()) Text("  $time", style = V4Theme.typography.xs, color = colors.textTertiary, maxLines = 1, modifier = Modifier.testTag("friend-request-time-${request.id}"))
            }
            val message = request.message?.trim().orEmpty()
            if (message.isNotEmpty()) {
                val (styled, inline) = com.redcode.im.androidapp.feature.chat.v4.rememberV4InlineEmojiText(androidx.compose.ui.text.AnnotatedString(message))
                Text(styled, inlineContent = inline, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
        }
        when (row.tail) {
            V4RequestTail.RespondButtons ->
                if (submitting) {
                    V4Spinner()
                } else {
                    Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        V4Pill(appString(R.string.v4_ct_req_reject), onClick = { onRespond(false) }, modifier = Modifier.testTag("friend-request-decline-${request.id}"))
                        V4Pill(appString(R.string.v4_ct_req_accept), onClick = { onRespond(true) }, primary = true, modifier = Modifier.testTag("friend-request-accept-${request.id}"))
                    }
                }
            V4RequestTail.Waiting ->
                if (row.canWithdraw) {
                    V4Pill(appString(R.string.v4_ct_req_withdraw), onClick = onWithdraw, enabled = !submitting, modifier = Modifier.testTag("friend-request-withdraw-${request.id}"))
                } else {
                    V4StateLabel(appString(R.string.v4_ct_req_waiting))
                }
            V4RequestTail.Accepted -> V4StateLabel(appString(if (request.isIncoming) R.string.v4_ct_req_added else R.string.v4_ct_req_passed), ok = true)
            V4RequestTail.Declined -> V4StateLabel(appString(R.string.v4_ct_req_declined), muted = true)
            V4RequestTail.Withdrawn -> V4StateLabel(appString(R.string.v4_ct_req_withdrawn), muted = true)
        }
    }
}

// endregion

// region 添加好友

@Composable
internal fun V4AddFriendScreen(
    viewModel: ContactsViewModel,
    currentUserId: String,
    currentAccount: String,
    phoneRule: AccountPhoneRule?,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onOpenProfile: (Contact) -> Unit,
    onOpenChat: (Contact) -> Unit,
    onOpenScan: () -> Unit,
    onOpenMyQr: () -> Unit,
) {
    val colors = V4Theme.colors
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val modes = v4AddFriendModes(phoneRule)
    var mode by rememberSaveable { mutableStateOf(modes.first()) }
    if (mode !in modes) mode = modes.first()
    var input by rememberSaveable { mutableStateOf("") }
    var inputError by remember { mutableStateOf<String?>(null) }
    var searched by remember { mutableStateOf(false) }
    var requestTarget by remember { mutableStateOf<Contact?>(null) }
    // 发送失败（如对方隐私设置拒绝 40303）的提示固定显示在对应卡片下方，轻提示只有一行放不下长文案。
    var cardError by remember { mutableStateOf<Pair<String, String>?>(null) }
    val justSent = remember { mutableStateOf(setOf<String>()) }
    val toast = rememberV4ToastState()
    val phoneEmpty = appString(R.string.v4_ct_add_err_phone_empty)
    val usernameEmpty = appString(R.string.v4_ct_add_err_username_empty)
    val selfError = appString(R.string.v4_ct_add_err_self)
    val lengthTemplate = phoneRule?.let { appString(R.string.v4_ct_add_err_phone_len, it.localLength, filterPhoneDigits(input, it).length) }
    fun doSearch() {
        when (val result = v4AddFriendInput(mode, input, phoneRule, currentAccount)) {
            is V4AddFriendInput.Keyword -> {
                inputError = null
                searched = true
                viewModel.onQueryChange(result.keyword)
                viewModel.search()
            }
            V4AddFriendInput.PhoneEmpty -> inputError = phoneEmpty
            is V4AddFriendInput.PhoneLength -> inputError = lengthTemplate
            V4AddFriendInput.UsernameEmpty -> inputError = usernameEmpty
            V4AddFriendInput.Self -> inputError = selfError
        }
    }
    DisposableEffect(Unit) {
        onDispose {
            viewModel.onQueryChange("")
            viewModel.clearError()
        }
    }
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("add-friend-screen")) {
            Column(Modifier.fillMaxSize().imePadding()) {
                V4TopBar(
                    title = appString(R.string.add_friend),
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag("add-friend-back")) },
                )
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 16.dp).testTag("add-friend-scroll")) {
                    if (modes.size > 1) {
                        V4SegmentedControl(
                            items = modes.map { V4SegmentItem(appString(if (it == V4AddFriendMode.Phone) R.string.v4_ct_add_phone else R.string.v4_ct_add_username)) },
                            selectedIndex = modes.indexOf(mode),
                            onSelect = {
                                mode = modes[it]
                                input = ""
                                inputError = null
                                searched = false
                                viewModel.onQueryChange("")
                            },
                            modifier = Modifier.padding(vertical = 8.dp).testTag("add-friend-mode"),
                        )
                    }
                    Spacer(Modifier.height(8.dp))
                    if (mode == V4AddFriendMode.Phone && phoneRule != null) {
                        V4Field(
                            value = input,
                            onValueChange = { input = filterPhoneDigits(it, phoneRule); inputError = null },
                            label = appString(R.string.v4_ct_add_phone),
                            placeholder = appString(R.string.v4_ct_add_phone_placeholder, phoneRule.localLength),
                            prefix = "+${phoneRule.countryCode}",
                            hint = appString(R.string.v4_ct_add_phone_hint, phoneRule.countryCode, phoneRule.localLength),
                            error = inputError,
                            keyboardType = KeyboardType.Number,
                            imeAction = ImeAction.Search,
                            onImeAction = ::doSearch,
                            fieldTag = "add-friend-query",
                        )
                    } else {
                        V4Field(
                            value = input,
                            onValueChange = { input = it; inputError = null },
                            label = appString(R.string.v4_ct_add_username),
                            placeholder = appString(R.string.v4_ct_add_username_placeholder),
                            prefix = "@",
                            hint = appString(R.string.v4_ct_add_username_hint),
                            error = inputError,
                            imeAction = ImeAction.Search,
                            onImeAction = ::doSearch,
                            fieldTag = "add-friend-query",
                        )
                    }
                    Spacer(Modifier.height(14.dp))
                    V4WideButton(appString(R.string.search), onClick = ::doSearch, icon = R.drawable.v4_ic_search, modifier = Modifier.testTag("add-friend-search"))
                    Spacer(Modifier.height(18.dp))
                    when {
                        !searched -> {
                            Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(colors.sectionBackground)) {
                                V4SettingsRow(R.drawable.v4_ic_ct_scan, V4IconTint.Blue, appString(R.string.scan), subtitle = appString(R.string.v4_ct_add_scan_sub), onClick = onOpenScan)
                                V4SettingsRow(
                                    R.drawable.v4_ic_qr,
                                    V4IconTint.Teal,
                                    appString(R.string.v4_ct_add_my_qr),
                                    subtitle = currentAccount.takeIf { it.isNotBlank() }?.let { appString(R.string.v4_ct_add_my_qr_sub, it) },
                                    divider = true,
                                    onClick = onOpenMyQr,
                                )
                            }
                        }
                        uiState.isSearching -> V4Loading(Modifier.testTag("add-friend-loading"), text = appString(R.string.v4_ct_add_searching))
                        uiState.searchError != null ->
                            V4ErrorState(
                                title = uiState.searchError.orEmpty(),
                                actionLabel = appString(R.string.retry),
                                onRetry = ::doSearch,
                                modifier = Modifier.fillMaxWidth().testTag("add-friend-error"),
                            )
                        uiState.searchResults.isEmpty() ->
                            V4EmptyState(
                                title = appString(R.string.v4_ct_add_not_found_title),
                                text = appString(R.string.v4_ct_add_not_found_text),
                                icon = R.drawable.v4_ic_search,
                                modifier = Modifier.fillMaxWidth().testTag("add-friend-empty"),
                            )
                        else -> {
                            Text(
                                appString(R.string.search_results).uppercase(),
                                style = V4Theme.typography.sectionTitle,
                                color = colors.textSecondary,
                                modifier = Modifier.padding(start = 16.dp, bottom = 6.dp),
                            )
                            uiState.searchResults.take(5).forEach { contact ->
                                val relation = resolveContactRelation(contact.userId, currentUserId, uiState.contacts, uiState.incomingRequests, uiState.outgoingRequests)
                                V4AddFriendCard(
                                    contact = contact,
                                    action = v4AddFriendAction(relation, contact.userId in justSent.value),
                                    submitting = uiState.isSubmitting && requestTarget?.userId == contact.userId,
                                    error = cardError?.takeIf { it.first == contact.userId }?.second,
                                    accessToken = accessToken,
                                    avatarCacheRepository = avatarCacheRepository,
                                    onOpenProfile = { onOpenProfile(contact) },
                                    onMessage = { onOpenChat(contact) },
                                    onAdd = {
                                        cardError = null
                                        viewModel.onFriendRequestMessageChange("")
                                        requestTarget = contact
                                    },
                                    onAccept = {
                                        uiState.incomingRequests.firstOrNull { it.counterpartyUserId == contact.userId && it.isPending }?.let { request ->
                                            viewModel.respondRequest(request.id, true) { ok ->
                                                if (ok) toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_accepted_toast, contact.v4TitleName(false)))
                                            }
                                        }
                                    },
                                )
                                Spacer(Modifier.height(10.dp))
                            }
                        }
                    }
                    Spacer(Modifier.height(40.dp))
                    Box(Modifier.navigationBarsPadding())
                }
            }
            V4FriendRequestAlert(
                target = requestTarget,
                viewModel = viewModel,
                onDismiss = { requestTarget = null },
                onSent = { contact ->
                    justSent.value = justSent.value + contact.userId
                    requestTarget = null
                    toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_request_sent_toast))
                },
                onFailed = { message ->
                    cardError = requestTarget?.let { it.userId to message }
                    requestTarget = null
                },
            )
            V4ToastHost(toast)
        }
    }
}

private fun filterPhoneDigits(raw: String, rule: AccountPhoneRule): String =
    com.redcode.im.androidapp.feature.auth.filterPhoneLocalNumber(raw, rule)

/** 搜索结果卡片（原型 `addCard`）：头像 64、名字（好友备注优先 + 昵称）、@账号、简介、主按钮与说明。 */
@Composable
private fun V4AddFriendCard(
    contact: Contact,
    action: V4AddFriendAction,
    submitting: Boolean,
    error: String?,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onOpenProfile: () -> Unit,
    onMessage: () -> Unit,
    onAdd: () -> Unit,
    onAccept: () -> Unit,
) {
    val colors = V4Theme.colors
    val friend = action == V4AddFriendAction.Message
    Column(
        Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(16.dp))
            .background(colors.sectionBackground)
            .padding(16.dp)
            .testTag("add-friend-card-${contact.userId}"),
    ) {
        Row(
            Modifier.fillMaxWidth().clickable(remember { MutableInteractionSource() }, indication = null, onClick = onOpenProfile),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            V4CachedAvatar(CachedAvatarKind.User, contact.userId, contact.avatarObjectKey, contact.v4TitleName(friend), accessToken, avatarCacheRepository, size = 64.dp)
            Column(Modifier.weight(1f)) {
                Text(contact.v4TitleName(friend), style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                if (friend) contact.v4OriginalName?.let { Text(appString(R.string.v4_ct_nickname, it), style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1) }
                if (contact.accountName.isNotBlank()) Text("@${contact.accountName}", style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1)
            }
            V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 14.dp, tint = colors.textTertiary)
        }
        contact.signature?.trim()?.takeIf { it.isNotEmpty() }?.let {
            Text(it, style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 10.dp))
        }
        Spacer(Modifier.height(14.dp))
        val tag = "send-friend-request-${contact.userId}"
        when (action) {
            V4AddFriendAction.Message -> V4WideButton(appString(R.string.v4_ct_qa_message), onClick = onMessage, icon = R.drawable.v4_ic_chats, modifier = Modifier.testTag(tag))
            V4AddFriendAction.Sent -> V4WideButton(appString(R.string.v4_ct_btn_sent), onClick = {}, icon = R.drawable.v4_ic_check, ghost = true, enabled = false, modifier = Modifier.testTag(tag))
            V4AddFriendAction.Pending -> V4WideButton(appString(R.string.v4_ct_btn_waiting), onClick = {}, icon = R.drawable.v4_ic_clock, ghost = true, enabled = false, modifier = Modifier.testTag(tag))
            V4AddFriendAction.Accept -> V4WideButton(appString(R.string.v4_ct_btn_accept), onClick = onAccept, icon = R.drawable.v4_ic_ct_user_check, modifier = Modifier.testTag(tag))
            V4AddFriendAction.Add -> V4WideButton(appString(R.string.add_friend), onClick = onAdd, icon = R.drawable.v4_ic_user_plus, enabled = !submitting, modifier = Modifier.testTag(tag))
            V4AddFriendAction.Self -> Unit
        }
        val note =
            when (action) {
                V4AddFriendAction.Message -> R.string.v4_ct_add_note_friend
                V4AddFriendAction.Sent -> R.string.v4_ct_add_note_sent
                V4AddFriendAction.Pending -> R.string.v4_ct_add_note_pending
                V4AddFriendAction.Accept -> R.string.v4_ct_add_note_incoming
                else -> null
            }
        note?.let { Text(appString(it), style = V4Theme.typography.xs, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.fillMaxWidth().padding(top = 8.dp)) }
        error?.let {
            Text(it, style = V4Theme.typography.sm, color = colors.danger, textAlign = TextAlign.Center, modifier = Modifier.fillMaxWidth().padding(top = 8.dp).testTag("add-friend-card-error"))
        }
    }
}

/** 添加好友弹窗（原型 `addFriendLayer`）：验证消息（选填，80 字）；被对方隐私拒绝时由调用方提示。 */
@Composable
private fun androidx.compose.foundation.layout.BoxScope.V4FriendRequestAlert(
    target: Contact?,
    viewModel: ContactsViewModel,
    onDismiss: () -> Unit,
    onSent: (Contact) -> Unit,
    onFailed: (String) -> Unit,
) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    var last by remember { mutableStateOf<Contact?>(null) }
    if (target != null) last = target
    val contact = last
    V4FormAlert(
        visible = target != null,
        title = appString(R.string.add_friend),
        text = contact?.let { appString(R.string.v4_ct_add_dialog_text, it.v4TitleName(false)) },
        confirmLabel = appString(R.string.v4_ct_add_dialog_send),
        confirmEnabled = !uiState.isSubmitting,
        confirmTag = "add-friend-send",
        onConfirm = {
            contact?.let { c ->
                viewModel.addContact(c) { ok, message -> if (ok) onSent(c) else onFailed(message.orEmpty()) }
            }
        },
        onDismiss = onDismiss,
    ) {
        V4Field(
            value = uiState.friendRequestMessage,
            onValueChange = viewModel::onFriendRequestMessageChange,
            label = appString(R.string.friend_request_message),
            placeholder = appString(R.string.friend_request_message_hint),
            suffix = "${uiState.friendRequestMessage.length}/$FRIEND_REQUEST_MESSAGE_LIMIT",
            singleLine = false,
            minLines = 2,
            fieldTag = "add-friend-message",
        )
    }
}

// endregion

// region 资料页

private enum class V4ProfileSubpage { Profile, Remark }

/**
 * 用户资料（原型 `userView`）及其“设置备注”子页。联系人 Tab 与聊天 / 群里打开资料共用。
 * 打开时拉取一次最新资料（手机号等隐私字段以服务端返回为准）与黑名单。
 */
@Composable
fun V4UserProfileFlow(
    contact: Contact,
    viewModel: ContactsViewModel,
    blockedViewModel: BlockedUsersViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    currentUserId: String,
    presence: UserPresence?,
    directChat: ChatSummary?,
    onBack: () -> Unit,
    onOpenPrivateChat: (Contact, Boolean) -> Unit,
    onToggleMute: (ChatSummary) -> Unit,
    onOpenReport: (Contact) -> Unit,
    onDeleted: () -> Unit,
    onContactUpdated: (Contact) -> Unit,
) {
    var current by remember(contact.userId) { mutableStateOf(contact) }
    var sub by remember(contact.userId) { mutableStateOf(V4ProfileSubpage.Profile) }
    LaunchedEffect(contact.userId) {
        viewModel.fetchUser(current) { fetched ->
            current = fetched.copy(remark = fetched.remark ?: current.remark)
            onContactUpdated(current)
        }
        blockedViewModel.refresh()
    }
    BackHandler(enabled = sub == V4ProfileSubpage.Remark) { sub = V4ProfileSubpage.Profile }
    RedCodeSubpageHost(
        route = SubpageRoute("v4-profile:${contact.userId}:${sub.name}", if (sub == V4ProfileSubpage.Remark) 1 else 0, sub),
        modifier = Modifier.fillMaxSize(),
    ) { r ->
        when (r.payloadAs<V4ProfileSubpage>() ?: V4ProfileSubpage.Profile) {
            V4ProfileSubpage.Profile ->
                V4UserProfileScreen(
                    contact = current,
                    viewModel = viewModel,
                    blockedViewModel = blockedViewModel,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    currentUserId = currentUserId,
                    presence = presence,
                    directChat = directChat,
                    onBack = onBack,
                    onOpenPrivateChat = { search -> onOpenPrivateChat(current, search) },
                    onToggleMute = onToggleMute,
                    onEditRemark = { sub = V4ProfileSubpage.Remark },
                    onOpenReport = { onOpenReport(current) },
                    onDeleted = onDeleted,
                )
            V4ProfileSubpage.Remark ->
                V4RemarkScreen(
                    contact = current,
                    viewModel = viewModel,
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    onBack = { sub = V4ProfileSubpage.Profile },
                    onSaved = { updated ->
                        current = updated
                        onContactUpdated(updated)
                        sub = V4ProfileSubpage.Profile
                    },
                )
        }
    }
}

@Composable
private fun V4UserProfileScreen(
    contact: Contact,
    viewModel: ContactsViewModel,
    blockedViewModel: BlockedUsersViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    currentUserId: String,
    presence: UserPresence?,
    directChat: ChatSummary?,
    onBack: () -> Unit,
    onOpenPrivateChat: (search: Boolean) -> Unit,
    onToggleMute: (ChatSummary) -> Unit,
    onEditRemark: () -> Unit,
    onOpenReport: () -> Unit,
    onDeleted: () -> Unit,
) {
    val colors = V4Theme.colors
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val blockedState by blockedViewModel.uiState.collectAsStateWithLifecycle()
    val relation = resolveContactRelation(contact.userId, currentUserId, uiState.contacts, uiState.incomingRequests, uiState.outgoingRequests)
    val friend = relation == ContactRelation.Friend
    val blocked = blockedState.users.any { it.userId == contact.userId }
    var requestSent by remember(contact.userId) { mutableStateOf(false) }
    val primary = v4ProfilePrimary(relation, blocked, requestSent)
    val now = rememberTickingNow()
    val toast = rememberV4ToastState()
    val clipboard = LocalClipboard.current
    val scope = rememberCoroutineScope()
    var menuOpen by remember { mutableStateOf(false) }
    var confirmDelete by remember { mutableStateOf(false) }
    var confirmBlock by remember { mutableStateOf(false) }
    var confirmUnblock by remember { mutableStateOf(false) }
    var requestOpen by remember { mutableStateOf(false) }
    var requestError by remember(contact.userId) { mutableStateOf<String?>(null) }
    val title = contact.v4TitleName(friend)
    val copiedLabel: (String) -> String = { label -> com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_copied, label) }
    fun copy(text: String, label: String) {
        scope.launch { clipboard.setClipEntry(ClipEntry(ClipData.newPlainText("plain text", text))) }
        toast.show(copiedLabel(label))
    }
    val incomingRequestId = uiState.incomingRequests.firstOrNull { it.counterpartyUserId == contact.userId && it.status == FriendRequestStatus.Pending }?.id
    val usernameLabel = appString(R.string.v4_ct_username)
    val phoneLabel = appString(R.string.v4_ct_phone)
    // 019 FR-020 / FR-021 / FR-030：定时静音、媒体分段、按会话翻译。
    val muteController = com.redcode.im.androidapp.feature.roomprofile.rememberRoomMuteController(fallbackToggle = onToggleMute, onMessage = toast::show)
    val translateController = com.redcode.im.androidapp.feature.roomprofile.rememberRoomTranslationController(onMessage = toast::show)
    val muteClock = com.redcode.im.androidapp.feature.roomprofile.rememberMuteClock()
    val directMuted = directChat?.isEffectivelyMuted(muteClock) == true
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("contact-profile-screen")) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = null,
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag("contact-profile-back")) },
                    actions = {
                        if (friend) V4RoundButton(onClick = onEditRemark, text = appString(R.string.edit), modifier = Modifier.testTag("contact-profile-edit"))
                    },
                )
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState())) {
                    // 头部（原型 `.profile-hero`）
                    Column(Modifier.fillMaxWidth().padding(top = 4.dp, bottom = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                        V4CachedAvatar(CachedAvatarKind.User, contact.userId, contact.avatarObjectKey, title, accessToken, avatarCacheRepository, size = 96.dp, online = presence?.online == true && !blocked)
                        Text(
                            title,
                            style = V4Theme.typography.xl.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.text,
                            textAlign = TextAlign.Center,
                            maxLines = 2,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.padding(start = 24.dp, end = 24.dp, top = 12.dp).testTag("contact-profile-name"),
                        )
                        if (friend) contact.v4OriginalName?.let {
                            Text(appString(R.string.v4_ct_nickname, it), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 2.dp).testTag("contact-profile-original"))
                        }
                        val status = presenceSubtitle(presence, now)
                        when {
                            blocked -> Text(appString(R.string.v4_ct_profile_blocked), style = V4Theme.typography.sm, color = colors.textSecondary, modifier = Modifier.padding(top = 4.dp))
                            status != null ->
                                Text(
                                    presenceSubtitleText(status),
                                    style = V4Theme.typography.sm,
                                    color = if (status.isOnline) colors.accent else colors.textSecondary,
                                    modifier = Modifier.padding(top = 4.dp).testTag("contact-profile-presence"),
                                )
                        }
                    }
                    // 主操作
                    when (primary) {
                        V4ProfilePrimary.FriendActions ->
                            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                V4QuickAction(R.drawable.v4_ic_chats, appString(R.string.v4_ct_qa_message), Modifier.weight(1f).testTag("contact-profile-message")) { onOpenPrivateChat(false) }
                                if (directChat != null) {
                                    V4QuickAction(
                                        if (directMuted) R.drawable.v4_ic_mute else R.drawable.v4_ic_bell,
                                        appString(if (directMuted) R.string.unmute else R.string.mute),
                                        Modifier.weight(1f).testTag("contact-profile-mute"),
                                    ) { muteController.onQuickAction(directChat) }
                                }
                                V4QuickAction(R.drawable.v4_ic_search, appString(R.string.search), Modifier.weight(1f).testTag("contact-profile-search")) { onOpenPrivateChat(true) }
                                V4QuickAction(R.drawable.v4_ic_more_h, appString(R.string.v4_ct_more), Modifier.weight(1f).testTag("contact-profile-more")) { menuOpen = true }
                            }
                        V4ProfilePrimary.None -> Unit
                        else ->
                            Row(Modifier.fillMaxWidth().padding(horizontal = 16.dp), horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                                Box(Modifier.weight(1f)) {
                                    when (primary) {
                                        V4ProfilePrimary.Unblock -> V4WideButton(appString(R.string.v4_ct_unblock), { confirmUnblock = true }, icon = R.drawable.v4_ic_ct_block, ghost = true, modifier = Modifier.testTag("contact-profile-unblock"))
                                        V4ProfilePrimary.Pending -> V4WideButton(appString(R.string.v4_ct_btn_waiting), {}, icon = R.drawable.v4_ic_clock, ghost = true, enabled = false, modifier = Modifier.testTag("contact-profile-request-sent"))
                                        V4ProfilePrimary.Accept ->
                                            V4WideButton(appString(R.string.v4_ct_btn_accept), {
                                                incomingRequestId?.let { id ->
                                                    viewModel.respondRequest(id, true) { ok -> if (ok) toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_accepted_toast, title)) }
                                                }
                                            }, icon = R.drawable.v4_ic_ct_user_check, modifier = Modifier.testTag("contact-profile-accept"))
                                        else -> V4WideButton(appString(R.string.add_friend), { viewModel.onFriendRequestMessageChange(""); requestOpen = true }, icon = R.drawable.v4_ic_user_plus, modifier = Modifier.testTag("contact-profile-add-friend"))
                                    }
                                }
                                Box(
                                    Modifier
                                        .size(48.dp)
                                        .background(colors.accentSoft, RoundedCornerShape(14.dp))
                                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { menuOpen = true }
                                        .testTag("contact-profile-more"),
                                    contentAlignment = Alignment.Center,
                                ) { V4Icon(R.drawable.v4_ic_more_h, contentDescription = appString(R.string.v4_ct_more), tint = colors.accent) }
                            }
                    }
                    requestError?.takeIf { primary == V4ProfilePrimary.Add }?.let {
                        Text(it, style = V4Theme.typography.sm, color = colors.danger, textAlign = TextAlign.Center, modifier = Modifier.fillMaxWidth().padding(start = 24.dp, end = 24.dp, top = 10.dp).testTag("contact-profile-friend-request-error"))
                    }
                    if (primary == V4ProfilePrimary.Add) {
                        Row(
                            Modifier.padding(start = 16.dp, end = 16.dp, top = 12.dp).fillMaxWidth().background(colors.sectionBackground, RoundedCornerShape(12.dp)).padding(12.dp).testTag("contact-profile-stranger-note"),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            V4Icon(R.drawable.v4_ic_info, contentDescription = null, size = 18.dp, tint = colors.textSecondary)
                            Text(appString(R.string.v4_ct_profile_stranger_note), style = V4Theme.typography.sm, color = colors.textSecondary)
                        }
                    }
                    Spacer(Modifier.height(16.dp))
                    // 信息区：按服务端返回字段显示（手机号缺字段即不显示）。
                    val infoRows = v4ProfileInfoRows(contact, friend)
                    if (infoRows.isNotEmpty()) {
                        V4Section(modifier = Modifier.testTag("contact-profile-info-card")) {
                            infoRows.forEachIndexed { index, row ->
                                when (row) {
                                    is V4ProfileInfoRow.Remark ->
                                        V4InfoCell(row.remark ?: appString(R.string.not_set), appString(R.string.remark), index > 0, unset = row.remark == null, chevron = true, tag = "contact-profile-remark", onClick = onEditRemark)
                                    is V4ProfileInfoRow.Username ->
                                        V4InfoCell("@${row.username}", usernameLabel, index > 0, link = true, tag = "contact-profile-account-id") { copy("@${row.username}", usernameLabel) }
                                    is V4ProfileInfoRow.Phone -> V4InfoCell(row.phone, phoneLabel, index > 0, tag = "contact-profile-phone") { copy(row.phone, phoneLabel) }
                                    is V4ProfileInfoRow.Bio -> V4InfoCell(row.text, appString(R.string.v4_ct_bio), index > 0, tag = "contact-profile-bio", onClick = null)
                                }
                            }
                        }
                    }
                    if (friend && directChat != null) {
                        com.redcode.im.androidapp.feature.roomprofile.roomMutedUntilText(directChat, muteClock)?.let {
                            Text(it, style = V4Theme.typography.xs, color = colors.textSecondary, textAlign = TextAlign.Center, modifier = Modifier.fillMaxWidth().padding(bottom = 8.dp).testTag("contact-profile-muted-until"))
                        }
                        com.redcode.im.androidapp.feature.roomprofile.V4RoomTranslationSection(translateController, directChat)
                        com.redcode.im.androidapp.feature.roomprofile.V4RoomMediaSection(directChat.roomId, onMessage = toast::show)
                    }
                    if (relation != ContactRelation.Self) {
                        V4Section(modifier = Modifier.testTag("contact-profile-actions-card")) {
                            var first = true
                            if (friend) {
                                V4ListRow(appString(R.string.delete_friend), tone = V4RowTone.Danger, leading = { V4Icon(R.drawable.v4_ic_trash, null, size = 20.dp, tint = colors.danger) }, onClick = { confirmDelete = true }, modifier = Modifier.testTag("contact-profile-delete"))
                                first = false
                            }
                            if (blocked) {
                                V4ListRow(appString(R.string.v4_ct_unblock), tone = V4RowTone.Accent, divider = !first, leading = { V4Icon(R.drawable.v4_ic_ct_block, null, size = 20.dp, tint = colors.accent) }, onClick = { confirmUnblock = true }, modifier = Modifier.testTag("contact-profile-unblock-row"))
                            } else {
                                V4ListRow(appString(R.string.v4_ct_block), tone = V4RowTone.Danger, divider = !first, leading = { V4Icon(R.drawable.v4_ic_ct_block, null, size = 20.dp, tint = colors.danger) }, onClick = { confirmBlock = true }, modifier = Modifier.testTag("contact-profile-block"))
                            }
                            V4ListRow(appString(R.string.report), tone = V4RowTone.Danger, divider = true, leading = { V4Icon(R.drawable.v4_ic_ct_flag, null, size = 20.dp, tint = colors.danger) }, onClick = onOpenReport, modifier = Modifier.testTag("contact-profile-report"))
                        }
                    }
                    Spacer(Modifier.height(40.dp))
                    Box(Modifier.navigationBarsPadding())
                }
            }
            V4ActionSheet(
                visible = menuOpen,
                title = title,
                onDismiss = { menuOpen = false },
                cancelLabel = appString(R.string.v4_action_cancel),
                actions = v4ProfileMenu(relation, blocked).map { item ->
                    when (item) {
                        V4ProfileMenuItem.EditRemark -> V4SheetAction(appString(R.string.v4_ct_set_remark), R.drawable.v4_ic_pencil) { menuOpen = false; onEditRemark() }
                        V4ProfileMenuItem.Block -> V4SheetAction(appString(R.string.v4_ct_block), R.drawable.v4_ic_ct_block, danger = true) { menuOpen = false; confirmBlock = true }
                        V4ProfileMenuItem.Unblock -> V4SheetAction(appString(R.string.v4_ct_unblock), R.drawable.v4_ic_ct_block) { menuOpen = false; confirmUnblock = true }
                        V4ProfileMenuItem.DeleteFriend -> V4SheetAction(appString(R.string.delete_friend), R.drawable.v4_ic_trash, danger = true) { menuOpen = false; confirmDelete = true }
                        V4ProfileMenuItem.Report -> V4SheetAction(appString(R.string.report), R.drawable.v4_ic_ct_flag, danger = true) { menuOpen = false; onOpenReport() }
                    }
                },
            )
            V4Alert(
                visible = confirmDelete,
                title = appString(R.string.delete_friend_title, title),
                text = appString(R.string.delete_friend_description),
                confirmLabel = appString(R.string.v4_ct_delete),
                danger = true,
                confirmTestTag = "contact-delete-confirm",
                onConfirm = {
                    viewModel.deleteFriend(contact) {
                        toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_deleted_toast))
                        onDeleted()
                    }
                },
                onDismiss = { confirmDelete = false },
            )
            V4Alert(
                visible = confirmBlock,
                title = appString(R.string.v4_ct_block_title),
                text = appString(R.string.v4_ct_block_text, title),
                confirmLabel = appString(R.string.v4_ct_block),
                danger = true,
                confirmTestTag = "contact-block-confirm",
                onConfirm = {
                    blockedViewModel.block(contact.userId, contact.accountName, contact.nickname ?: contact.displayName) { ok ->
                        toast.show(
                            if (ok) com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_blocked_toast)
                            else blockedViewModel.uiState.value.errorMessage ?: com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_block_failed),
                        )
                    }
                },
                onDismiss = { confirmBlock = false },
            )
            V4Alert(
                visible = confirmUnblock,
                title = appString(R.string.g2_unblock_title, title),
                text = appString(R.string.g2_unblock_body),
                confirmLabel = appString(R.string.g2_unblock),
                confirmTestTag = "contact-unblock-confirm",
                onConfirm = {
                    blockedViewModel.unblock(contact.userId) { ok ->
                        toast.show(
                            if (ok) com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_unblocked_toast)
                            else blockedViewModel.uiState.value.errorMessage.orEmpty(),
                        )
                    }
                },
                onDismiss = { confirmUnblock = false },
            )
            V4FriendRequestAlert(
                target = contact.takeIf { requestOpen },
                viewModel = viewModel,
                onDismiss = { requestOpen = false },
                onSent = {
                    requestOpen = false
                    requestSent = true
                    toast.show(com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_request_sent_toast))
                },
                onFailed = { message ->
                    requestOpen = false
                    requestError = message
                },
            )
            V4RoomMuteSheet(muteController)
            V4RoomTranslationSheets(translateController)
            V4ToastHost(toast)
        }
    }
}

/** 资料页快捷钮（原型 `.quick-actions button`）：分组卡片底色、图标在上文字在下。 */
@Composable
private fun V4QuickAction(icon: Int, label: String, modifier: Modifier = Modifier, onClick: () -> Unit) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Column(
        modifier
            .height(62.dp)
            .background(if (pressed) colors.bgHover else colors.sectionBackground, RoundedCornerShape(12.dp))
            .clickable(interaction, indication = null, role = Role.Button, onClick = onClick),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        V4Icon(icon, contentDescription = null, size = 22.dp, tint = colors.accent)
        Text(label, style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Medium), color = colors.accent, maxLines = 1, modifier = Modifier.padding(top = 3.dp))
    }
}

/** 资料信息行（原型 `infoCell`）：值在上、小号标签在下。 */
@Composable
private fun V4InfoCell(
    value: String,
    label: String,
    divider: Boolean,
    unset: Boolean = false,
    link: Boolean = false,
    chevron: Boolean = false,
    tag: String,
    onClick: (() -> Unit)?,
) {
    val colors = V4Theme.colors
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    Row(
        Modifier
            .fillMaxWidth()
            .background(if (pressed) colors.bgHover else Color.Transparent)
            .v4TopDivider(divider, colors.separator, 16.dp)
            .then(if (onClick != null) Modifier.clickable(interaction, indication = null, role = Role.Button, onClick = onClick) else Modifier)
            .padding(horizontal = 16.dp, vertical = 9.dp)
            .testTag(tag),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(
                value,
                style = V4Theme.typography.md,
                color = when {
                    unset -> colors.textTertiary
                    link -> colors.link
                    else -> colors.text
                },
            )
            Text(label, style = V4Theme.typography.xs, color = colors.textSecondary)
        }
        if (chevron) V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 14.dp, tint = colors.textTertiary)
    }
}

/** 设置备注（原型 `remarkView`）：顶栏“保存”，头像 + 原昵称 + 账号，备注输入（计数）与说明，可清除。 */
@Composable
private fun V4RemarkScreen(
    contact: Contact,
    viewModel: ContactsViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onSaved: (Contact) -> Unit,
) {
    val colors = V4Theme.colors
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    var draft by remember(contact.userId) { mutableStateOf(contact.remark.orEmpty()) }
    val toast = rememberV4ToastState()
    val savedText = appString(R.string.v4_ct_remark_saved)
    val original = contact.nickname ?: contact.displayName
    fun save(value: String) {
        viewModel.updateRemark(contact, value) { updated ->
            toast.show(savedText)
            onSaved(updated)
        }
    }
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("contact-remark-screen")) {
            Column(Modifier.fillMaxSize().imePadding()) {
                V4TopBar(
                    title = appString(R.string.v4_ct_set_remark),
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag("contact-remark-back")) },
                    actions = {
                        V4RoundButton(
                            onClick = { if (!uiState.isUpdatingRemark && v4RemarkChanged(contact.remark, draft)) save(draft) },
                            text = appString(if (uiState.isUpdatingRemark) R.string.saving else R.string.save),
                            modifier = Modifier.testTag("contact-remark-save"),
                        )
                    },
                )
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState()).padding(horizontal = 16.dp)) {
                    Column(Modifier.fillMaxWidth().padding(vertical = 16.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                        V4CachedAvatar(CachedAvatarKind.User, contact.userId, contact.avatarObjectKey, original, accessToken, avatarCacheRepository, size = 64.dp)
                        Text(original, style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold), color = colors.text, modifier = Modifier.padding(top = 8.dp))
                        if (contact.accountName.isNotBlank()) Text("@${contact.accountName}", style = V4Theme.typography.sm, color = colors.textSecondary)
                    }
                    V4Field(
                        value = draft,
                        onValueChange = { draft = v4NormalizeRemarkDraft(it) },
                        label = appString(R.string.v4_ct_remark_label),
                        placeholder = appString(R.string.v4_ct_remark_placeholder),
                        suffix = "${draft.length}/$V4_REMARK_MAX",
                        hint = appString(R.string.v4_ct_remark_hint),
                        error = uiState.errorMessage,
                        onImeAction = { if (v4RemarkChanged(contact.remark, draft)) save(draft) },
                        fieldTag = "contact-remark-input",
                    )
                    if (!contact.remark.isNullOrBlank()) {
                        Spacer(Modifier.height(20.dp))
                        Box(
                            Modifier
                                .fillMaxWidth()
                                .height(46.dp)
                                .background(colors.sectionBackground, RoundedCornerShape(12.dp))
                                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                                    draft = ""
                                    save("")
                                }
                                .testTag("contact-remark-clear"),
                            contentAlignment = Alignment.Center,
                        ) { Text(appString(R.string.v4_ct_remark_clear), style = V4Theme.typography.md, color = colors.danger) }
                    }
                    Spacer(Modifier.height(16.dp))
                    Box(Modifier.navigationBarsPadding())
                }
            }
            V4ToastHost(toast)
        }
    }
}

// endregion

// region 黑名单

@Composable
internal fun V4BlockedScreen(
    viewModel: BlockedUsersViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onOpenProfile: (BlockedUser) -> Unit,
) {
    val colors = V4Theme.colors
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    var confirm by remember { mutableStateOf<BlockedUser?>(null) }
    var lastConfirm by remember { mutableStateOf<BlockedUser?>(null) }
    if (confirm != null) lastConfirm = confirm
    val toast = rememberV4ToastState()
    val rows = v4BlockedRows(state.users)
    V4ShellChrome {
        Box(Modifier.fillMaxSize().background(colors.groupedBackground).testTag("blocked-users-screen")) {
            Column(Modifier.fillMaxSize()) {
                V4TopBar(
                    title = appString(R.string.v4_ct_blocked),
                    style = V4TopBarStyle.Grouped,
                    navigation = { V4BackButton(onBack, Modifier.testTag("blocked-back")) },
                )
                LazyColumn(Modifier.fillMaxSize(), contentPadding = PaddingValues(bottom = 40.dp)) {
                    when {
                        state.isLoading && rows.isEmpty() -> item { V4Loading(Modifier.padding(top = 24.dp)) }
                        state.errorMessage != null && rows.isEmpty() ->
                            item { V4ErrorState(title = state.errorMessage.orEmpty(), actionLabel = appString(R.string.retry), onRetry = viewModel::refresh, modifier = Modifier.fillMaxWidth().padding(top = 32.dp)) }
                        rows.isEmpty() ->
                            item {
                                V4EmptyState(
                                    title = appString(R.string.v4_ct_blocked_empty_title),
                                    text = appString(R.string.v4_ct_blocked_foot),
                                    icon = R.drawable.v4_ic_ct_block,
                                    modifier = Modifier.fillMaxWidth().padding(top = 32.dp).testTag("blocked-empty"),
                                )
                            }
                        else ->
                            item {
                                V4Section(title = appString(R.string.v4_ct_blocked_count, rows.size), footer = appString(R.string.v4_ct_blocked_foot)) {
                                    rows.forEachIndexed { index, row ->
                                        Row(
                                            Modifier
                                                .fillMaxWidth()
                                                .heightIn(min = 58.dp)
                                                .v4TopDivider(index > 0, colors.separator, 68.dp)
                                                .clickable(remember { MutableInteractionSource() }, indication = null) { onOpenProfile(row.user) }
                                                .padding(horizontal = 14.dp, vertical = 8.dp)
                                                .testTag("blocked-user-${row.user.userId}"),
                                            verticalAlignment = Alignment.CenterVertically,
                                            horizontalArrangement = Arrangement.spacedBy(12.dp),
                                        ) {
                                            V4CachedAvatar(CachedAvatarKind.User, row.user.userId, null, row.user.displayName, accessToken, avatarCacheRepository, size = 42.dp, avatarUrl = row.user.avatarUrl)
                                            Column(Modifier.weight(1f)) {
                                                Text(row.user.displayName, style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                                Text(row.subtitle, style = V4Theme.typography.sm, color = colors.textSecondary, maxLines = 1, overflow = TextOverflow.Ellipsis)
                                            }
                                            V4Pill(
                                                appString(R.string.v4_ct_unblock_short),
                                                onClick = { confirm = row.user },
                                                enabled = state.operatingUserId == null,
                                                modifier = Modifier.testTag("blocked-unblock-${row.user.userId}"),
                                            )
                                        }
                                    }
                                }
                            }
                    }
                    item { Box(Modifier.navigationBarsPadding()) }
                }
            }
            V4Alert(
                visible = confirm != null,
                title = appString(R.string.g2_unblock_title, lastConfirm?.displayName.orEmpty()),
                text = appString(R.string.g2_unblock_body),
                confirmLabel = appString(R.string.g2_unblock),
                confirmTestTag = "blocked-unblock-confirm",
                onConfirm = {
                    confirm?.let { user ->
                        viewModel.unblock(user.userId) { ok ->
                            toast.show(if (ok) com.redcode.im.androidapp.ui.i18n.AppText.string(R.string.v4_ct_unblocked_toast) else viewModel.uiState.value.errorMessage.orEmpty())
                        }
                    }
                },
                onDismiss = { confirm = null },
            )
            V4ToastHost(toast)
        }
    }
}

// endregion
