package com.redcode.im.androidapp

import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.data.auth.InMemoryAuthRepository
import com.redcode.im.androidapp.data.blocked.InMemoryBlockedRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.feedback.InMemoryFeedbackRepository
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.usersettings.UserSettings
import com.redcode.im.androidapp.data.usersettings.UserSettingsPatch
import com.redcode.im.androidapp.data.usersettings.UserSettingsRepository
import com.redcode.im.androidapp.data.usersettings.UserSettingsResetResult
import com.redcode.im.androidapp.feature.auth.AuthViewModel
import com.redcode.im.androidapp.feature.settings.BlockedUsersViewModel
import com.redcode.im.androidapp.feature.settings.ChatSettingsViewModel
import com.redcode.im.androidapp.feature.settings.DeactivateViewModel
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementViewModel
import com.redcode.im.androidapp.feature.settings.FeedbackViewModel
import com.redcode.im.androidapp.feature.settings.LoginDevicesViewModel
import com.redcode.im.androidapp.feature.settings.LoginHistoryViewModel
import com.redcode.im.androidapp.feature.settings.PasswordViewModel
import com.redcode.im.androidapp.feature.settings.SettingsViewModel
import com.redcode.im.androidapp.feature.settings.VersionViewModel
import com.redcode.im.androidapp.feature.settings.v4.V4ChatFolderManager
import com.redcode.im.androidapp.feature.settings.v4.V4FolderData
import com.redcode.im.androidapp.feature.settings.v4.V4SettingsScreen
import com.redcode.im.androidapp.feature.settings.v4.V4StAccountPage
import com.redcode.im.androidapp.feature.settings.v4.V4UserSettingsController
import com.redcode.im.androidapp.ui.v4.V4Theme

/** 插桩用例里的设置页依赖（默认全部为内存实现）。 */
class V4SettingsTestDeps(
    val settings: SettingsViewModel = SettingsViewModel(InMemorySettingsRepository()),
    val auth: AuthViewModel = AuthViewModel(InMemoryAuthRepository()),
    val password: PasswordViewModel = PasswordViewModel(InMemoryAuthRepository()),
    val feedback: FeedbackViewModel = FeedbackViewModel(InMemoryFeedbackRepository()),
    val version: VersionViewModel =
        VersionViewModel(com.redcode.im.androidapp.update.UpdateController.disabled(kotlinx.coroutines.MainScope())),
    val deactivate: DeactivateViewModel = DeactivateViewModel(InMemoryAuthRepository()),
    val loginDevices: LoginDevicesViewModel = LoginDevicesViewModel(InMemoryAuthRepository()),
    val loginHistory: LoginHistoryViewModel = LoginHistoryViewModel(InMemoryAuthRepository()),
    val blockedUsers: BlockedUsersViewModel = BlockedUsersViewModel(InMemoryBlockedRepository()),
    val chat: ChatSettingsViewModel? = null,
    val e2ee: E2eeDeviceManagementViewModel? = null,
    /** 默认无服务端设置（与 v3 服务端一致，只显示本机项）；传 [InMemoryUserSettingsRepository] 可显示服务端项。 */
    val userSettings: V4UserSettingsController = V4UserSettingsController(repository = null),
    val currentUser: AuthUser = AuthUser(id = "me", accountName = "redcode", displayName = "RedCode"),
)

/**
 * 插桩用例里的 v4 设置页宿主（011 T031：v3 `SettingsScreen` 已删除）。
 * 与 `RedCodeApp.kt` 相同：`V4SettingsScreen` + `V4SettingsAccountPages`；外观、收藏、贴纸由调用方回调处理。
 */
@Composable
fun V4SettingsTestHost(
    deps: V4SettingsTestDeps,
    initialAccountPage: V4StAccountPage? = null,
    onOpenAppearance: () -> Unit = {},
    onOpenFavorites: () -> Unit = {},
    onOpenMyStickers: () -> Unit = {},
    onLogout: () -> Unit = {},
    onExit: () -> Unit = {},
    withTheme: Boolean = true,
) {
    val folderData =
        remember(deps) {
            val chatRepository = InMemoryChatRepository()
            V4FolderData(
                folders = emptyList(),
                limit = 0,
                supported = false,
                chats = emptyList(),
                manager = V4ChatFolderManager(repository = null, chatRepository = chatRepository),
            )
        }
    val content: @Composable () -> Unit = {
        V4Theme {
            V4SettingsScreen(
                settingsViewModel = deps.settings,
                chatSettingsViewModel = deps.chat,
                userSettings = deps.userSettings,
                folderData = folderData,
                deviceCount = null,
                blockedCount = null,
                appearanceSummary = "",
                onOpenAppearance = onOpenAppearance,
                onOpenFavorites = onOpenFavorites,
                onOpenMyStickers = onOpenMyStickers,
                onLogout = onLogout,
                accountPage = { page, open, back ->
                    V4SettingsAccountPages(
                        page = page,
                        open = open,
                        back = back,
                        currentUser = deps.currentUser,
                        accessToken = "",
                        avatarCacheRepository = null,
                        authViewModel = deps.auth,
                        settingsViewModel = deps.settings,
                        passwordViewModel = deps.password,
                        feedbackViewModel = deps.feedback,
                        versionViewModel = deps.version,
                        deactivateViewModel = deps.deactivate,
                        loginDevicesViewModel = deps.loginDevices,
                        loginHistoryViewModel = deps.loginHistory,
                        blockedUsersViewModel = deps.blockedUsers,
                        e2eeDeviceViewModel = deps.e2ee,
                    )
                },
                initialAccountPage = initialAccountPage,
                onExit = onExit,
            )
        }
    }
    if (withTheme) TestAppTheme(content) else content()
}

/** 内存版服务端设置（让隐私 / 通知页显示服务端项，如已读回执）。 */
class InMemoryUserSettingsRepository(
    private var current: UserSettings = UserSettings(),
) : UserSettingsRepository {
    override suspend fun fetch(): UserSettings = current

    override suspend fun update(patch: UserSettingsPatch): UserSettings {
        current = current.applying(patch)
        return current
    }

    override suspend fun resetNotifications(): UserSettingsResetResult = UserSettingsResetResult(current, roomsReset = 0)
}
