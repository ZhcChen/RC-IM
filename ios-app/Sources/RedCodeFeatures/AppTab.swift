/// v4 底部四个 Tab：聊天 / 联系人 / 设置 / 我的（原型 `ui-v4/mobile/app.js` 的 `TABS`）。
/// v3 的“发现”Tab 已取消，其入口归属见 `V4ShellEntryMigration`。
public enum AppTab: String, CaseIterable, Identifiable, Equatable, Hashable, Sendable {
    case chats
    case contacts
    case settings
    case mine

    public var id: String { rawValue }

    public var titleKey: String {
        switch self {
        case .chats:
            "nav_chats"
        case .contacts:
            "nav_contacts"
        case .settings:
            "settings"
        case .mine:
            "nav_me"
        }
    }

    public var title: String { RedCodeL10n.string(titleKey) }

    /// 底栏图标（v4 图标名，原型 `tabbar()`：chats / user / settings）；“我的”用自己的小头像，没有图标。
    public var v4IconName: String? {
        switch self {
        case .chats:
            "chats"
        case .contacts:
            "user"
        case .settings:
            "settings"
        case .mine:
            nil
        }
    }

    /// 底栏项的无障碍标识（UI 测试按它切换 Tab，不依赖文案）。
    public var accessibilityID: String { "bottom-tab-\(rawValue)" }

    /// 底部导航最大角标数字，超出显示 `99+`（Android MAX_BOTTOM_TAB_BADGE_COUNT）。
    public static let maxBadgeCount = 99

    /// 聊天=未读总数，联系人=待处理好友申请数 + 待处理群邀请数；为 0 的 Tab 不出现在结果里（Android mainTabBadgeCounts）。
    public static func badgeCounts(unreadMessages: Int, pendingFriendRequests: Int, pendingGroupInvitations: Int = 0) -> [AppTab: Int] {
        var counts: [AppTab: Int] = [:]
        if unreadMessages > 0 {
            counts[.chats] = unreadMessages
        }
        let contactsTotal = max(pendingFriendRequests, 0) + max(pendingGroupInvitations, 0)
        if contactsTotal > 0 {
            counts[.contacts] = contactsTotal
        }
        return counts
    }

    public static func badgeLabel(for count: Int) -> String? {
        if count <= 0 {
            return nil
        }
        return count > maxBadgeCount ? "\(maxBadgeCount)+" : String(count)
    }
}
