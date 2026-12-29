import SwiftUI

// v4 导航外壳的纯定义：聊天页“+”菜单、“我的”页入口、推送路由，以及 v3 入口迁移表。
// 这里不含界面，全部可单测（Tests/RedCodeFeaturesTests/V4ShellTests.swift）。

/// 聊天页右上角“+”菜单（原型 `chatlist.js` 的 `openPlus()`）：新建聊天 / 新建群组 / 添加好友 / 扫一扫。
public enum V4PlusMenuEntry: String, CaseIterable, Identifiable, Hashable, Sendable {
    case newChat = "new-chat"
    case newGroup = "new-group"
    case addFriend = "add-friend"
    case scan

    public var id: String { rawValue }

    public var titleKey: String {
        switch self {
        case .newChat: "v4_menu_new_chat"
        case .newGroup: "v4_menu_new_group"
        case .addFriend: "contacts_add_friend"
        case .scan: "discover_scan"
        }
    }

    public var title: String { RedCodeL10n.string(titleKey) }

    /// 原型图标：pencil / users / userPlus / scan。
    public var iconName: String {
        switch self {
        case .newChat: "pencil"
        case .newGroup: "users"
        case .addFriend: "user_plus"
        case .scan: "scan"
        }
    }

    public var accessibilityID: String { "chats-plus-\(rawValue)" }

    /// 点击后的去向。
    public enum Target: Equatable, Sendable {
        /// 切到另一个 Tab（目前没有菜单项使用；保留给以后需要跳 Tab 的入口）。
        case tab(AppTab)
        /// 在聊天 Tab 的导航栈里推入现有 v3 页面，返回回到聊天列表。
        case push
    }

    public var target: Target {
        // 四项都在聊天 Tab 的导航栈里打开：新建聊天为 v4 选人页，其余三项是现有页面。
        .push
    }

    /// 当前可用的菜单项；没有群管理能力时不显示“新建群组”（与 v3 联系人页的规则一致）。
    public static func available(groupsEnabled: Bool) -> [V4PlusMenuEntry] {
        allCases.filter { $0 != .newGroup || groupsEnabled }
    }
}

/// “我的”页入口（原型 `settings.js` 的 `profileView`，只保留 v3 已有的功能）。
public enum V4MineEntry: String, CaseIterable, Identifiable, Hashable, Sendable {
    case profile
    case myQRCode = "my-qr-code"
    case favorites
    case accountSecurity = "account-security"
    case userAgreement = "user-agreement"
    case privacyPolicy = "privacy-policy"

    public var id: String { rawValue }

    public var titleKey: String {
        switch self {
        case .profile: "mine_profile_title"
        case .myQRCode: "my_qr_code"
        case .favorites: "my_favorites"
        case .accountSecurity: "account_security"
        case .userAgreement: "legal_user_agreement_title"
        case .privacyPolicy: "legal_privacy_policy_title"
        }
    }

    public var title: String { RedCodeL10n.string(titleKey) }

    public var iconName: String {
        switch self {
        case .profile: "pencil"
        case .myQRCode: "qr"
        case .favorites: "star"
        case .accountSecurity: "shield"
        case .userAgreement: "file"
        case .privacyPolicy: "lock"
        }
    }

    public var tint: V4IconTint {
        switch self {
        case .profile: .blue
        case .myQRCode: .blue
        case .favorites: .purple
        case .accountSecurity: .yellow
        case .userAgreement, .privacyPolicy: .gray
        }
    }

    /// v3 已有标识沿用（`mine-profile`、`mine-my-qr-code`），其余按同一规则补齐。
    public var accessibilityID: String { "mine-\(rawValue)" }

    /// 在页面中的位置。
    public enum Placement: Equatable, Sendable {
        /// 顶栏左侧按钮。
        case topBarLeading
        /// 头像 + 顶栏右侧“编辑”。
        case hero
        /// 分组卡片里的行（第几组）。
        case section(Int)
    }

    public var placement: Placement {
        switch self {
        case .myQRCode: .topBarLeading
        case .profile: .hero
        case .favorites, .accountSecurity: .section(0)
        case .userAgreement, .privacyPolicy: .section(1)
        }
    }

    /// 某一组里的行，按声明顺序。
    public static func rows(inSection index: Int) -> [V4MineEntry] {
        allCases.filter { $0.placement == .section(index) }
    }

    public static let sectionCount = 2

    /// 头像下方的快捷操作（原型 `.quick-actions` 里 v3 有对应功能的两项）。
    public static let quickActions: [V4MineEntry] = [.profile, .myQRCode]
}

/// 入口在 v4 外壳里的位置。
public enum V4ShellLocation: Equatable, Hashable, Sendable {
    /// 底部 Tab 根页。
    case tab(AppTab)
    /// 聊天页“+”菜单里的一项。
    case chatsPlusMenu(V4PlusMenuEntry)
    /// 联系人页顶栏左侧的扫一扫（原型 `contacts.js` 的 `contactsView` 顶栏）。
    case contactsTopBarScan
    /// “我的”页上的入口。
    case mine(V4MineEntry)

    /// 入口所在的 Tab。
    public var tab: AppTab {
        switch self {
        case let .tab(tab): tab
        case .chatsPlusMenu: .chats
        case .contactsTopBarScan: .contacts
        case .mine: .mine
        }
    }

    /// 入口控件的无障碍标识（Tab 根页为底栏项）。
    public var accessibilityID: String {
        switch self {
        case let .tab(tab): tab.accessibilityID
        case let .chatsPlusMenu(entry): entry.accessibilityID
        case .contactsTopBarScan: "contacts.scan"
        case let .mine(entry): entry.accessibilityID
        }
    }
}

/// v3 入口迁移表：原“发现”Tab 的全部入口，以及原“我的”首页的全部入口，在 v4 外壳里各自的归属。
/// 新增 v3 入口时必须在这里登记，`V4ShellTests` 校验没有入口落空。
public struct V4ShellEntryMigration: Equatable, Sendable, Identifiable {
    /// v3 入口所在页面。
    public enum Origin: String, Sendable {
        case discoverTab = "discover"
        case mineHome = "mine"
    }

    public let origin: Origin
    /// v3 入口的无障碍标识或本地化 key（v3 首页的行没有标识，用标题 key）。
    public let legacyID: String
    /// 主要归属。
    public let location: V4ShellLocation
    /// 原型里同一功能的其它入口。
    public let alsoAt: [V4ShellLocation]

    public init(origin: Origin, legacyID: String, location: V4ShellLocation, alsoAt: [V4ShellLocation] = []) {
        self.origin = origin
        self.legacyID = legacyID
        self.location = location
        self.alsoAt = alsoAt
    }

    public var id: String { "\(origin.rawValue):\(legacyID)" }

    public var locations: [V4ShellLocation] { [location] + alsoAt }

    /// v3 发现首页的入口（`discover-scan`、`discover-my-qr`）。
    /// 扫一扫：聊天页“+”菜单，联系人页顶栏左侧也有一个（原型两处都有）；我的二维码：“我的”页顶栏与快捷操作。
    public static let discover: [V4ShellEntryMigration] = [
        V4ShellEntryMigration(
            origin: .discoverTab, legacyID: "discover-scan", location: .chatsPlusMenu(.scan), alsoAt: [.contactsTopBarScan]
        ),
        V4ShellEntryMigration(origin: .discoverTab, legacyID: "discover-my-qr", location: .mine(.myQRCode)),
    ]

    /// v3“我的”首页（已由 `V4MineTabView` 取代）的入口：头像资料、二维码、收藏、账号与安全、设置、协议、隐私。
    public static let mine: [V4ShellEntryMigration] = [
        V4ShellEntryMigration(origin: .mineHome, legacyID: "mine-profile", location: .mine(.profile)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "mine-my-qr-code", location: .mine(.myQRCode)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "my_favorites", location: .mine(.favorites)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "account_security", location: .mine(.accountSecurity)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "settings", location: .tab(.settings)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "legal_user_agreement_title", location: .mine(.userAgreement)),
        V4ShellEntryMigration(origin: .mineHome, legacyID: "legal_privacy_policy_title", location: .mine(.privacyPolicy)),
    ]

    public static let all: [V4ShellEntryMigration] = discover + mine
}

/// 点击推送 / 前台提醒后外壳要做的事：切到哪个 Tab，以及外壳是否自己消费掉这次跳转
/// （否则留给该 Tab 的根页读取后再打开具体页面）。
public struct V4ShellNotificationRoute: Equatable, Sendable {
    public let tab: AppTab
    public let consumedByShell: Bool

    public init(tab: AppTab, consumedByShell: Bool) {
        self.tab = tab
        self.consumedByShell = consumedByShell
    }

    /// 好友申请：切到联系人并消费；群邀请：切到联系人，由联系人页打开群邀请页；会话：切到聊天，由聊天页打开会话。
    public static func route(for destination: PushNavigationDestination) -> V4ShellNotificationRoute {
        switch destination {
        case .friendRequests:
            V4ShellNotificationRoute(tab: .contacts, consumedByShell: true)
        case .groupInvitations:
            V4ShellNotificationRoute(tab: .contacts, consumedByShell: false)
        case .chat:
            V4ShellNotificationRoute(tab: .chats, consumedByShell: false)
        }
    }
}

public extension V4ThemeMode {
    /// 应用根部的 `preferredColorScheme`：手动浅/深色时强制（状态栏、键盘、系统弹窗一起变），跟随系统时不干预。
    var preferredColorScheme: ColorScheme? {
        switch self {
        case .system: nil
        case .light: .light
        case .dark: .dark
        }
    }
}

/// 外壳尺寸。
public enum V4ShellMetrics {
    /// 根页列表末尾为悬浮底栏留出的高度（原型各根页末尾的 `height: 96px`：底栏 56 + 距底 21 + 间距 19），从屏幕底边算起。
    public static let bottomClearance: CGFloat = 96

    /// 根页需要额外加的底部安全区：系统底部安全区（Home 指示条）已占的部分不重复计。
    public static func rootInset(safeAreaBottom: CGFloat) -> CGFloat {
        max(bottomClearance - max(safeAreaBottom, 0), 0)
    }

    /// “+”菜单距安全区顶部 / 右侧（原型 `.cl-pop`：top 54、right 12、宽 200）。
    public static let plusMenuTop: CGFloat = 54
    public static let plusMenuTrailing: CGFloat = 12
    public static let plusMenuWidth: CGFloat = 200
}
