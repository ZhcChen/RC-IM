package com.redcode.im.androidapp

import androidx.compose.runtime.Composable
import com.redcode.im.androidapp.core.model.RoomInfo
import com.redcode.im.androidapp.data.reports.InMemoryReportRepository
import com.redcode.im.androidapp.data.rooms.RoomRepository
import com.redcode.im.androidapp.data.rooms.UnavailableGroupInviteLinkRepository
import com.redcode.im.androidapp.feature.contacts.ReportViewModel
import com.redcode.im.androidapp.feature.rooms.GroupLandingPage
import com.redcode.im.androidapp.feature.rooms.GroupManagementViewModel
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupsScreen
import com.redcode.im.androidapp.ui.v4.V4Theme

/** 插桩用例里的 v4 群组页宿主（011 T031：群组全部路由已是 v4，替代旧的 v3 `GroupManagementScreen`）。 */
@Composable
fun V4GroupsTestHost(
    viewModel: GroupManagementViewModel,
    repository: RoomRepository,
    currentUserId: String,
    initialPage: GroupLandingPage = GroupLandingPage.Directory,
    initialArg: String? = null,
    reportViewModel: ReportViewModel = ReportViewModel(InMemoryReportRepository()),
    onBack: () -> Unit = {},
    onOpenGroupChat: (RoomInfo) -> Unit = {},
    bridge: com.redcode.im.androidapp.feature.rooms.v4.V4GroupsChatBridge = com.redcode.im.androidapp.feature.rooms.v4.V4GroupsChatBridge(),
) {
    TestAppTheme {
        V4Theme {
            V4GroupsScreen(
                viewModel = viewModel,
                reportViewModel = reportViewModel,
                inviteLinkRepository = UnavailableGroupInviteLinkRepository,
                roomRepository = repository,
                currentUserId = currentUserId,
                accessToken = "token",
                avatarCacheRepository = null,
                onBack = onBack,
                onOpenGroupChat = onOpenGroupChat,
                initialPage = initialPage,
                initialArg = initialArg,
                bridge = bridge,
            )
        }
    }
}

/** 单页用例的 v4 主题包装。 */
@Composable
fun V4TestTheme(content: @Composable () -> Unit) {
    TestAppTheme { V4Theme(content = content) }
}
