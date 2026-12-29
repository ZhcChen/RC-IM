package com.redcode.im.androidapp.ui.v4.shell

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.v4.V4Appearance
import com.redcode.im.androidapp.ui.v4.V4BottomBarItem
import com.redcode.im.androidapp.ui.v4.V4Colors
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.v4Colors

/**
 * v4 导航外壳的纯逻辑（011 T026）：底栏 Tab、聊天页“+”菜单、v3 入口迁移表、系统栏图标颜色、
 * 外观偏好到壳的映射。不依赖 Compose 运行时，全部可在 JVM 单测里验证。
 */

/**
 * 底栏四个 Tab（原型 `mobile/app.js` 的 `TABS = chats / contacts / settings / profile`）。
 * v3 的“发现”Tab 已取消，其入口见 [V3Entry] 迁移表。
 *
 * [iconRes] 为空表示用当前用户头像作图标（“我的”）。[topBarStyle] 对应原型顶栏底色：
 * 聊天、联系人为白底，设置、我的为分组底色（`.topbar.grouped`）。
 */
enum class V4ShellTab(
    val key: String,
    @param:StringRes val labelRes: Int,
    @param:DrawableRes val iconRes: Int?,
    val topBarStyle: V4TopBarStyle,
    /** 顶栏是否显示标题（原型“我的”页顶栏只有两侧按钮，没有标题）。 */
    val showsTitle: Boolean = true,
) {
    Chats("chats", R.string.nav_chats, R.drawable.v4_ic_chats, V4TopBarStyle.Plain),
    Contacts("contacts", R.string.nav_contacts, R.drawable.v4_ic_user, V4TopBarStyle.Plain),
    Settings("settings", R.string.settings, R.drawable.v4_ic_settings, V4TopBarStyle.Grouped),
    Mine("profile", R.string.nav_me, null, V4TopBarStyle.Grouped, showsTitle = false),
    ;

    /** 底栏项的测试标签（沿用 v3 的 `bottom-tab-<名称>` 约定）。 */
    val testTag: String get() = "bottom-tab-$name"

    val usesAvatarIcon: Boolean get() = iconRes == null

    companion object {
        val Default = Chats

        fun fromKey(key: String?): V4ShellTab = entries.firstOrNull { it.key == key } ?: Default
    }
}

/** 底栏角标文字：0 不显示，超过 99 显示 “99+”。 */
fun v4ShellBadgeLabel(count: Int): String? =
    when {
        count <= 0 -> null
        count > V4_SHELL_MAX_BADGE -> "$V4_SHELL_MAX_BADGE+"
        else -> count.toString()
    }

const val V4_SHELL_MAX_BADGE: Int = 99

/**
 * 生成底栏项。聊天 Tab 带未读角标；联系人 Tab 的待处理角标（好友申请 + 群邀请）是 v3 已有能力，保留；
 * “我的”用头像，[meName] 只在头像图片不可用时用于首字母占位。
 */
fun v4ShellBottomBarItems(
    label: (V4ShellTab) -> String,
    badgeCounts: Map<V4ShellTab, Int>,
    meName: String,
): List<V4BottomBarItem> =
    V4ShellTab.entries.map { tab ->
        V4BottomBarItem(
            key = tab.key,
            label = label(tab),
            icon = tab.iconRes,
            badge = v4ShellBadgeLabel(badgeCounts[tab] ?: 0),
            avatarName = if (tab.usesAvatarIcon) meName.ifBlank { "?" } else null,
            testTag = tab.testTag,
        )
    }

/**
 * 聊天页右上角“+”菜单（原型 `pages/chatlist.js` 的 `openPlus()`），顺序与原型一致。
 * [testTag] 沿用 v3 会话页菜单的标签，已有界面测试不需要改选择器。
 */
enum class V4PlusMenuAction(
    @param:StringRes val labelRes: Int,
    @param:DrawableRes val iconRes: Int,
    val testTag: String,
) {
    /** 新建聊天：v3 没有独立的选人页，进入联系人 Tab 选择好友发起（完整选人页属于 T027）。 */
    NewChat(R.string.v4_nav_new_chat, R.drawable.v4_ic_pencil, "chat-list-new-chat"),

    /** 新建群组：v3 的“创建群聊”页。 */
    NewGroup(R.string.v4_nav_new_group, R.drawable.v4_ic_users, "chat-list-create-group"),

    /** 添加好友：v3 的添加好友页（联系人 Tab 内）。 */
    AddFriend(R.string.add_friend, R.drawable.v4_ic_user_plus, "chat-list-add-friend"),

    /** 扫一扫：v3 的扫码页（原“发现”Tab 唯一入口）。 */
    Scan(R.string.scan, R.drawable.v4_ic_scan, "chat-list-scan"),
}

/** 入口在新外壳里的位置。 */
enum class V4EntrySlot {
    /** 底栏 Tab 本身。 */
    Tab,

    /** 顶栏左侧按钮。 */
    TopBarStart,

    /** 顶栏右侧按钮。 */
    TopBarEnd,

    /** 聊天页“+”菜单。 */
    PlusMenu,

    /** 页面内容里的一行 / 一个区域。 */
    PageRow,
}

data class V4EntryPlacement(
    val tab: V4ShellTab,
    val slot: V4EntrySlot,
    val plusAction: V4PlusMenuAction? = null,
)

/** v3 入口原来所在的位置。 */
enum class V3EntryOrigin { DiscoverTab, ChatListMenu, ChatListHeader, ContactsMenu, MineTab }

/**
 * 换壳时需要重新安置的全部 v3 入口：原“发现”Tab、会话页与联系人页的“☰”菜单、“我的”Tab 根页。
 * 这些页面的其它内容（会话列表、联系人目录、设置各条目）原样挂在对应 Tab 下，不在此表。
 */
enum class V3Entry(val origin: V3EntryOrigin) {
    /** “发现”Tab 的唯一入口：扫一扫。 */
    DiscoverScan(V3EntryOrigin.DiscoverTab),

    ChatListAddFriend(V3EntryOrigin.ChatListMenu),
    ChatListCreateGroup(V3EntryOrigin.ChatListMenu),
    ChatListScan(V3EntryOrigin.ChatListMenu),
    ChatListSearch(V3EntryOrigin.ChatListHeader),

    ContactsAddFriend(V3EntryOrigin.ContactsMenu),
    ContactsCreateGroup(V3EntryOrigin.ContactsMenu),

    MineProfile(V3EntryOrigin.MineTab),
    MineMyQrCode(V3EntryOrigin.MineTab),
    MineFavorites(V3EntryOrigin.MineTab),
    MineAccountSecurity(V3EntryOrigin.MineTab),
    MineSettings(V3EntryOrigin.MineTab),
    MineUserAgreement(V3EntryOrigin.MineTab),
    MinePrivacyPolicy(V3EntryOrigin.MineTab),
}

/**
 * 入口迁移表：每个 v3 入口在新外壳中的位置（至少一处）。`when` 穷举，新增 [V3Entry] 不安置就编译不过。
 */
fun v4EntryPlacements(entry: V3Entry): List<V4EntryPlacement> =
    when (entry) {
        // 扫一扫：聊天页“+”菜单（任务要求），联系人页顶栏左侧（原型 contacts 顶栏）。
        V3Entry.DiscoverScan,
        V3Entry.ChatListScan,
        -> listOf(
            V4EntryPlacement(V4ShellTab.Chats, V4EntrySlot.PlusMenu, V4PlusMenuAction.Scan),
            V4EntryPlacement(V4ShellTab.Contacts, V4EntrySlot.TopBarStart),
        )
        V3Entry.ChatListAddFriend,
        V3Entry.ContactsAddFriend,
        -> listOf(
            V4EntryPlacement(V4ShellTab.Chats, V4EntrySlot.PlusMenu, V4PlusMenuAction.AddFriend),
            V4EntryPlacement(V4ShellTab.Contacts, V4EntrySlot.TopBarEnd),
        )
        // 创建群聊：聊天页“+”菜单；联系人页“群聊”目录里的创建入口不变。
        V3Entry.ChatListCreateGroup,
        V3Entry.ContactsCreateGroup,
        -> listOf(V4EntryPlacement(V4ShellTab.Chats, V4EntrySlot.PlusMenu, V4PlusMenuAction.NewGroup))
        V3Entry.ChatListSearch -> listOf(V4EntryPlacement(V4ShellTab.Chats, V4EntrySlot.PageRow))
        // 编辑资料：我的页顶栏右侧“编辑”，以及资料头部整块可点。
        V3Entry.MineProfile -> listOf(
            V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.TopBarEnd),
            V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.PageRow),
        )
        V3Entry.MineMyQrCode -> listOf(V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.TopBarStart))
        V3Entry.MineFavorites -> listOf(V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.PageRow))
        // 账号与安全：我的页保留一行（原型 profile 页有），设置 Tab 里也有同一条目。
        V3Entry.MineAccountSecurity -> listOf(
            V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.PageRow),
            V4EntryPlacement(V4ShellTab.Settings, V4EntrySlot.PageRow),
        )
        // “我的 → 设置”变成独立的设置 Tab。
        V3Entry.MineSettings -> listOf(V4EntryPlacement(V4ShellTab.Settings, V4EntrySlot.Tab))
        V3Entry.MineUserAgreement,
        V3Entry.MinePrivacyPolicy,
        -> listOf(V4EntryPlacement(V4ShellTab.Mine, V4EntrySlot.PageRow))
    }

/** 系统栏下方实际显示的内容类型，用来决定状态栏 / 导航栏图标颜色。 */
enum class V4ShellSurface {
    /** v3 整页（登录、子页面、聊天页等）：固定浅色。 */
    LegacyPage,

    /** Tab 根页：顶栏是 v4 顶栏（随主题），正文暂时仍是 v3 页面（浅色）。 */
    TabRoot,

    /** 完整的 v4 页面（如外观设置）：上下都随 v4 主题。 */
    V4Page,
}

/**
 * 系统栏图标颜色。`lightIcons = true` 表示浅色（白色）图标，用在深色底上。
 */
data class V4SystemBarIcons(
    val statusBarLightIcons: Boolean,
    val navigationBarLightIcons: Boolean,
)

/**
 * 系统栏图标颜色随 v4 主题深浅色（T025 评审遗留）：以栏下方实际内容的深浅为准。
 * - v3 整页始终浅色底 → 深色图标。
 * - Tab 根页：状态栏在 v4 顶栏上，随主题；导航栏压在正文上，正文迁到 v4（[tabBodyFollowsTheme]）前保持深色图标。
 * - v4 整页：两处都随主题。
 */
fun v4ShellSystemBarIcons(
    dark: Boolean,
    surface: V4ShellSurface,
    tabBodyFollowsTheme: Boolean = false,
): V4SystemBarIcons =
    when (surface) {
        V4ShellSurface.LegacyPage -> V4SystemBarIcons(statusBarLightIcons = false, navigationBarLightIcons = false)
        V4ShellSurface.TabRoot -> V4SystemBarIcons(statusBarLightIcons = dark, navigationBarLightIcons = dark && tabBodyFollowsTheme)
        V4ShellSurface.V4Page -> V4SystemBarIcons(statusBarLightIcons = dark, navigationBarLightIcons = dark)
    }

/**
 * 壳层实际使用的外观：把持久化偏好（可能尚未读出）与系统深色状态解析为主题参数。
 * 偏好未读出时用默认值（跟随系统、天空蓝、标准字号，见 [com.redcode.im.androidapp.ui.v4.V4ThemeMode.Default]）。
 */
data class V4ShellAppearance(
    val appearance: V4Appearance,
    val dark: Boolean,
) {
    val colors: V4Colors get() = v4Colors(dark, appearance.accentId)
}

fun v4ShellAppearance(persisted: V4Appearance?, systemDark: Boolean): V4ShellAppearance {
    val appearance = (persisted ?: V4Appearance.Default).normalized()
    return V4ShellAppearance(appearance = appearance, dark = appearance.themeMode.isDark(systemDark))
}
