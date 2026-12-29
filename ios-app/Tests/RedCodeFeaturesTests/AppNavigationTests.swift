import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures

final class AppNavigationTests: XCTestCase {
    func testTabsAreChatsContactsSettingsMine() {
        // v4 外壳：聊天 / 联系人 / 设置 / 我的（原型 TABS），v3 的“发现”已取消。
        XCTAssertEqual(AppTab.allCases, [.chats, .contacts, .settings, .mine])
        XCTAssertEqual(AppTab.allCases.map(\.rawValue), ["chats", "contacts", "settings", "mine"])
        // 正常版：默认西语；切到简体 / 繁體中文或英文后标签随之变化。
        defer { RedCodeL10n.override = nil }
        RedCodeL10n.override = nil
        XCTAssertEqual(AppTab.allCases.map(\.title), ["Chats", "Contactos", "Configuración", "Yo"])
        RedCodeL10n.override = .simplifiedChinese
        XCTAssertEqual(AppTab.allCases.map(\.title), ["聊天", "联系人", "设置", "我的"])
        RedCodeL10n.override = .traditionalChinese
        XCTAssertEqual(AppTab.allCases.map(\.title), ["聊天", "聯絡人", "設定", "我的"])
        RedCodeL10n.override = .english
        XCTAssertEqual(AppTab.allCases.map(\.title), ["Chats", "Contacts", "Settings", "Me"])
    }

    func testTabIconsFollowPrototypeAndMineUsesAvatar() {
        XCTAssertEqual(AppTab.allCases.map(\.v4IconName), ["chats", "user", "settings", nil])
        XCTAssertEqual(
            AppTab.allCases.map(\.accessibilityID),
            ["bottom-tab-chats", "bottom-tab-contacts", "bottom-tab-settings", "bottom-tab-mine"]
        )
    }

    func testRoutesMapToTheirTab() {
        XCTAssertNil(AppRoute.login.tab)
        XCTAssertNil(AppRoute.resetPassword.tab)
        XCTAssertEqual(AppRoute.chat(roomID: "room-1").tab, .chats)
        XCTAssertEqual(AppRoute.groupSettings(roomID: "room-1").tab, .chats)
        XCTAssertEqual(AppRoute.contact(userID: "user-1").tab, .contacts)
        XCTAssertEqual(AppRoute.settings.tab, .settings)
        XCTAssertEqual(AppRoute.mine.tab, .mine)
    }

    func testBadgeCountsOnlyForChatsAndContacts() {
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 0, pendingFriendRequests: 0), [:])
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 3, pendingFriendRequests: 0), [.chats: 3])
        XCTAssertEqual(
            AppTab.badgeCounts(unreadMessages: 5, pendingFriendRequests: 2),
            [.chats: 5, .contacts: 2]
        )
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: -1, pendingFriendRequests: -2), [:])
    }

    func testBadgeLabelCapsAtNinetyNinePlus() {
        XCTAssertNil(AppTab.badgeLabel(for: 0))
        XCTAssertNil(AppTab.badgeLabel(for: -3))
        XCTAssertEqual(AppTab.badgeLabel(for: 1), "1")
        XCTAssertEqual(AppTab.badgeLabel(for: 99), "99")
        XCTAssertEqual(AppTab.badgeLabel(for: 100), "99+")
    }

    func testSessionStateReportsAuthentication() {
        XCTAssertFalse(AppSessionState.unauthenticated.isAuthenticated)
        XCTAssertTrue(AppSessionState.authenticated(userID: "u1").isAuthenticated)
    }

    func testSessionStateRestoresFromAuthSession() {
        let user = AuthUser(id: "u1", username: "user1")

        XCTAssertEqual(
            AppSessionState.from(session: AuthSession(token: "token", user: user)),
            .authenticated(userID: "u1")
        )
        XCTAssertEqual(
            AppSessionState.from(session: AuthSession(token: "", user: user)),
            .unauthenticated
        )
        XCTAssertEqual(AppSessionState.from(session: nil), .unauthenticated)
    }

    func testRoutesAreHashableForNavigationStackPath() {
        let routes: Set<AppRoute> = [
            .login,
            .chat(roomID: "room-1"),
            .contact(userID: "user-1"),
            .settings,
            .mine,
        ]

        XCTAssertTrue(routes.contains(.chat(roomID: "room-1")))
    }
}
