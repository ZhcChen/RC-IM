package com.redcode.im.androidapp.feature.rooms.v4

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateListOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.GroupInvitation
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.data.rooms.GroupInviteLinkRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.GroupMemberContactHost
import com.redcode.im.androidapp.feature.rooms.GroupMemberContactTarget
import com.redcode.im.androidapp.feature.rooms.GroupMemberDirectChatOpener
import com.redcode.im.androidapp.ui.components.RedCodeSubpageHost
import com.redcode.im.androidapp.ui.components.SubpageRoute
import com.redcode.im.androidapp.ui.components.payloadAs
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ToastHost
import com.redcode.im.androidapp.ui.v4.V4ToastState
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.rememberV4ToastState

// v4 群组模块（011 T029 Android，原型 `ui-v4/mobile/pages/groups.js`）：只重写视图层，复用 GroupManagementViewModel
// 与 v3 接口；邀请链接管理与链接加群页接 v4 新接口（GroupInviteLinkRepository）。
// 公告、规则、管理员、禁言管理、操作日志、邀请审批、改名 / 改简介、群邀请收件箱、举报与按群 ID 加群在 011 T031
// 换成 v4 页面（`V4GroupManagePages.kt`），全部路由都是 v4。

/** 群组页面（全部为 v4 页面；[isV4] 保留给外壳决定导航栏避让与状态栏颜色）。 */
internal sealed interface V4GxRoute {
    val key: String
    val isV4: Boolean get() = true

    data object Directory : V4GxRoute { override val key = "directory" }
    data object NewPick : V4GxRoute { override val key = "new-pick" }
    data object NewInfo : V4GxRoute { override val key = "new-info" }
    data class JoinLink(val code: String?) : V4GxRoute { override val key = "join-link:${code.orEmpty()}" }
    data object Profile : V4GxRoute { override val key = "profile" }
    data object Manage : V4GxRoute { override val key = "manage" }
    data object Members : V4GxRoute { override val key = "members" }
    data object RemoveMembers : V4GxRoute { override val key = "remove" }
    data object AddMembers : V4GxRoute { override val key = "add" }
    data object Requests : V4GxRoute { override val key = "requests" }
    data object Transfer : V4GxRoute { override val key = "transfer" }
    data object InviteLinks : V4GxRoute { override val key = "invite-links" }

    data object JoinById : V4GxRoute { override val key = "join-id" }
    data object Invitations : V4GxRoute { override val key = "invitations" }
    data class InvitationDetail(val invitation: GroupInvitation) : V4GxRoute { override val key = "invitation:${invitation.id}" }
    data object Admins : V4GxRoute { override val key = "admins" }
    data object AdminsAdd : V4GxRoute { override val key = "admins-add" }
    data object InviteApprovals : V4GxRoute { override val key = "invite-approvals" }
    data object Rules : V4GxRoute { override val key = "rules" }
    data object Mutes : V4GxRoute { override val key = "mutes" }
    data object MutesAdd : V4GxRoute { override val key = "mutes-add" }
    data object Logs : V4GxRoute { override val key = "logs" }
    data object Bans : V4GxRoute { override val key = "bans" }
    data object Announcement : V4GxRoute { override val key = "announcement" }
    data object Report : V4GxRoute { override val key = "report" }
    data object EditName : V4GxRoute { override val key = "edit-name" }
    data object EditDescription : V4GxRoute { override val key = "edit-description" }
}

/** 群资料页与聊天会话的联动（静音 / 置顶 / 会话内搜索 / 退群后关闭聊天），由外壳提供。 */
data class V4GroupsChatBridge(
    val chatFor: (roomId: String) -> ChatSummary? = { null },
    val onToggleMute: (ChatSummary) -> Unit = {},
    val onTogglePin: (ChatSummary) -> Unit = {},
    val onOpenChatSearch: (RoomInfo) -> Unit = {},
    /** 退出 / 解散成功：外壳关闭该群的聊天并刷新会话列表。 */
    val onLeftGroup: (roomId: String) -> Unit = {},
    /** 011 T049：群资料“更多 → 查看置顶消息”：外壳打开该群聊天并弹出置顶列表。 */
    val onOpenPinnedMessages: (RoomInfo) -> Unit = {},
    /** 011 T049：群资料“更多 → 清空聊天记录”：外壳打开该群聊天并弹出清空确认。 */
    val onClearHistory: (RoomInfo) -> Unit = {},
    /** 服务端是否保存消息（`message_runtime.server_storage_mode == persist`），否则不能清空聊天记录。 */
    val serverStoresMessages: () -> Boolean = { false },
)

/** 导航动作（页面通过它跳转，避免把整套栈传进页面）。 */
internal class V4GxNavigator(
    private val stack: MutableList<V4GxRoute>,
    private val exit: () -> Unit,
) {
    fun push(route: V4GxRoute) {
        stack.add(route)
    }

    fun replace(route: V4GxRoute) {
        if (stack.isNotEmpty()) stack.removeAt(stack.lastIndex)
        stack.add(route)
    }

    fun back() {
        if (stack.size <= 1) exit() else stack.removeAt(stack.lastIndex)
    }

    /** 回到栈里最近的 [route]；没有时退出群组页。 */
    fun popTo(route: V4GxRoute) {
        val index = stack.indexOfLast { it == route }
        if (index < 0) {
            exit()
        } else {
            while (stack.size > index + 1) stack.removeAt(stack.lastIndex)
        }
    }

    fun exit() = exit.invoke()
}

internal fun GroupLandingPage.v4InitialRoute(arg: String?): V4GxRoute =
    when (this) {
        GroupLandingPage.Directory -> V4GxRoute.Directory
        GroupLandingPage.Create -> V4GxRoute.NewPick
        GroupLandingPage.Settings -> V4GxRoute.Profile
        GroupLandingPage.Announcement -> V4GxRoute.Announcement
        GroupLandingPage.Invitations -> V4GxRoute.Invitations
        GroupLandingPage.JoinLink -> V4GxRoute.JoinLink(arg)
    }

/** 共享给各页面的依赖。 */
internal data class V4GxContext(
    val viewModel: GroupManagementViewModel,
    val inviteLinks: GroupInviteLinkRepository,
    val roomRepository: RoomRepository,
    val currentUserId: String,
    val accessToken: String,
    val avatarCacheRepository: AvatarCacheRepository?,
    val nav: V4GxNavigator,
    val toast: V4ToastState,
    val bridge: V4GroupsChatBridge,
    val onOpenGroupChat: (RoomInfo) -> Unit,
    val onOpenMemberCard: (GroupMemberContactTarget) -> Unit,
    val canOpenDirectChat: Boolean,
)

@Composable
fun V4GroupsScreen(
    viewModel: GroupManagementViewModel,
    reportViewModel: ReportViewModel,
    inviteLinkRepository: GroupInviteLinkRepository,
    roomRepository: RoomRepository,
    currentUserId: String,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
    onOpenGroupChat: (RoomInfo) -> Unit,
    initialPage: GroupLandingPage = GroupLandingPage.Directory,
    initialArg: String? = null,
    onOpenGroupMemberDirectChat: GroupMemberDirectChatOpener? = null,
    bridge: V4GroupsChatBridge = V4GroupsChatBridge(),
    /** v3 子页沿用的导航栏避让：011 T031 起全部路由都是 v4（自己处理避让），保留参数以兼容外壳调用。 */
    legacyInset: Modifier = Modifier,
    /** 当前页顶栏底色（null = v3 页面），交给外壳决定状态栏颜色。 */
    onSurfaceStyleChanged: (V4TopBarStyle?) -> Unit = {},
) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val stack = remember(initialPage, initialArg) { mutableStateListOf(initialPage.v4InitialRoute(initialArg)) }
    val toast = rememberV4ToastState()
    var memberCard by remember { mutableStateOf<GroupMemberContactTarget?>(null) }
    val navigator = remember(stack) { V4GxNavigator(stack, onBack) }
    val top = stack.lastOrNull() ?: V4GxRoute.Directory

    LaunchedEffect(initialPage, initialArg) {
        if (initialArg != null && initialPage != GroupLandingPage.Directory && initialPage != GroupLandingPage.JoinLink) {
            viewModel.openRoomSettings(initialArg)
        }
    }
    LaunchedEffect(top.isV4) { onSurfaceStyleChanged(if (top.isV4) V4TopBarStyle.Grouped else null) }
    DisposableEffect(Unit) { onDispose { onSurfaceStyleChanged(null) } }
    BackHandler(enabled = true) {
        if (top == V4GxRoute.Report) reportViewModel.reset()
        navigator.back()
    }

    if (onOpenGroupMemberDirectChat != null) {
        GroupMemberContactHost(
            target = memberCard,
            accessToken = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            onOpenDirectChat = onOpenGroupMemberDirectChat,
            onDismiss = { memberCard = null },
        )
    }

    val context =
        V4GxContext(
            viewModel = viewModel,
            inviteLinks = inviteLinkRepository,
            roomRepository = roomRepository,
            currentUserId = currentUserId,
            accessToken = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            nav = navigator,
            toast = toast,
            bridge = bridge,
            onOpenGroupChat = onOpenGroupChat,
            onOpenMemberCard = { memberCard = it },
            canOpenDirectChat = onOpenGroupMemberDirectChat != null,
        )
    val route = SubpageRoute(token = "v4-groups:${stack.joinToString("/") { it.key }}", depth = stack.size, payload = top)
    Box(Modifier.fillMaxSize().testTag("groups-screen")) {
        RedCodeSubpageHost(
            route = route,
            modifier = Modifier.fillMaxSize(),
            contentModifier = { r -> if (r.payloadAs<V4GxRoute>()?.isV4 == false) legacyInset else Modifier },
        ) { r ->
            val page = r.payloadAs<V4GxRoute>() ?: V4GxRoute.Directory
            val back = { navigator.back() }
            when (page) {
                V4GxRoute.Directory -> V4GroupsDirectoryPage(context, uiState)
                V4GxRoute.NewPick -> V4NewGroupPickPage(context, uiState)
                V4GxRoute.NewInfo -> V4NewGroupInfoPage(context, uiState)
                is V4GxRoute.JoinLink -> V4JoinByLinkPage(context, page.code)
                V4GxRoute.Profile -> V4GroupProfilePage(context, uiState)
                V4GxRoute.Manage -> V4GroupManagePage(context, uiState)
                V4GxRoute.Members -> V4GroupMembersPage(context, uiState, removal = false)
                V4GxRoute.RemoveMembers -> V4GroupMembersPage(context, uiState, removal = true)
                V4GxRoute.AddMembers -> V4AddMembersPage(context, uiState)
                V4GxRoute.Requests -> V4JoinRequestsPage(context, uiState)
                V4GxRoute.Transfer -> V4TransferPage(context, uiState)
                V4GxRoute.InviteLinks -> V4InviteLinksPage(context, uiState)
                V4GxRoute.JoinById -> V4GroupJoinByIdPage(uiState.join, viewModel, back, onOpenGroupChat)
                V4GxRoute.Invitations ->
                    V4GroupInvitationsPage(
                        uiState = uiState,
                        viewModel = viewModel,
                        onBack = back,
                        onOpenInvitation = { navigator.push(V4GxRoute.InvitationDetail(it)) },
                        toast = toast,
                    )
                is V4GxRoute.InvitationDetail -> V4GroupInvitationDetailPage(uiState, viewModel, page.invitation, back, toast)
                V4GxRoute.Admins -> V4GroupAdminsPage(uiState, viewModel, currentUserId, accessToken, avatarCacheRepository, back, toast, onOpenPicker = { navigator.push(V4GxRoute.AdminsAdd) })
                V4GxRoute.AdminsAdd -> V4GroupAdminsPage(uiState, viewModel, currentUserId, accessToken, avatarCacheRepository, back, toast, picking = true)
                V4GxRoute.InviteApprovals -> V4GroupInviteApprovalsPage(uiState, viewModel, currentUserId, back, toast)
                V4GxRoute.Rules -> V4GroupRulesPage(uiState, viewModel, currentUserId, back, toast)
                V4GxRoute.Mutes -> V4GroupMutesPage(uiState, viewModel, currentUserId, accessToken, avatarCacheRepository, back, toast, onOpenPicker = { navigator.push(V4GxRoute.MutesAdd) })
                V4GxRoute.MutesAdd -> V4GroupMutesPage(uiState, viewModel, currentUserId, accessToken, avatarCacheRepository, back, toast, picking = true, onPicked = back)
                V4GxRoute.Logs -> V4GroupOperationLogsPage(uiState, viewModel, back, toast)
                V4GxRoute.Bans -> uiState.selectedRoom?.let { room -> V4GroupBansPage(context, room.id) }
                V4GxRoute.Announcement -> V4GroupAnnouncementPage(uiState, viewModel, currentUserId, accessToken, avatarCacheRepository, back, toast)
                V4GxRoute.Report ->
                    uiState.selectedRoom?.let { room ->
                        V4GroupReportPage(
                            room = room,
                            viewModel = reportViewModel,
                            accessToken = accessToken,
                            avatarCacheRepository = avatarCacheRepository,
                            onBack = {
                                reportViewModel.reset()
                                back()
                            },
                            toast = toast,
                        )
                    }
                V4GxRoute.EditName ->
                    V4GroupTextEditPage(
                        uiState = uiState,
                        viewModel = viewModel,
                        title = appString(R.string.group_name),
                        placeholder = appString(R.string.g2_enter_new_group_name),
                        value = uiState.editName,
                        onValueChange = viewModel::onEditNameChange,
                        allowBlank = false,
                        multiline = false,
                        tag = "group-edit-name",
                        onBack = back,
                        accessToken = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        toast = toast,
                    )
                V4GxRoute.EditDescription ->
                    V4GroupTextEditPage(
                        uiState = uiState,
                        viewModel = viewModel,
                        title = appString(R.string.group_description),
                        placeholder = appString(R.string.g2_enter_group_description),
                        value = uiState.editDescription,
                        onValueChange = viewModel::onEditDescriptionChange,
                        allowBlank = true,
                        multiline = true,
                        tag = "group-edit-description",
                        onBack = back,
                        toast = toast,
                    )
            }
        }
        V4ToastHost(toast)
    }
}

/**
 * 聊天消息里点到群邀请链接（`https://www.imchatly.com/g/<code>` 或 `a.imchatly.com`）时的处理：由外壳提供，
 * 打开应用内加群页；未提供时按普通链接在浏览器打开。
 */
val LocalGroupInviteLinkOpener = androidx.compose.runtime.staticCompositionLocalOf<((String) -> Unit)?> { null }

/** 把 ViewModel 的成功 / 失败反馈转成轻提示（v4 页面不再显示 v3 的提示条）。 */
@Composable
internal fun V4GxFeedback(context: V4GxContext, info: String?, error: String?) {
    LaunchedEffect(info, error) {
        val message = error ?: info
        if (message != null) {
            context.toast.show(message)
            context.viewModel.clearFeedback()
        }
    }
}
