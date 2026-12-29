import SwiftUI
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 导航外壳（011 T026）：Tab 定义、聊天页“+”菜单、“发现”入口归属、推送路由、外观偏好作用到外壳。
@MainActor
final class V4ShellTests: XCTestCase {
    private var suiteName = ""
    private var defaults: UserDefaults!

    override func setUp() async throws {
        suiteName = UserDefaults.testSuiteName("V4ShellTests.")
        defaults = UserDefaults(suiteName: suiteName)
        RedCodeL10n.override = nil
    }

    override func tearDown() async throws {
        UserDefaults.removeTestSuite(suiteName)
        defaults = nil
        RedCodeL10n.override = nil
    }

    private static func containsHan(_ text: String) -> Bool {
        text.unicodeScalars.contains { (0x4E00 ... 0x9FFF).contains($0.value) }
    }

    // MARK: 底栏

    func testBottomBarHasFourTabsWithMineAvatarAndCappedBadges() {
        let avatar = V4Avatar(name: "Lucía Gómez", size: 24)
        let items = V4ShellFrame<EmptyView>.barItems(badgeCounts: [.chats: 120, .contacts: 2], selfAvatar: avatar)

        XCTAssertEqual(items.map(\.id), [.chats, .contacts, .settings, .mine])
        XCTAssertEqual(items.map(\.title), ["Chats", "Contactos", "Configuración", "Yo"])
        XCTAssertEqual(items.map(\.accessibilityID), ["bottom-tab-chats", "bottom-tab-contacts", "bottom-tab-settings", "bottom-tab-mine"])
        // 聊天未读角标沿用 99+ 上限；设置、我的没有角标。
        XCTAssertEqual(items.map(\.badgeText), ["99+", "2", nil, nil])

        let glyphs: [String] = items.map { item in
            switch item.glyph {
            case let .icon(name): "icon:\(name)"
            case .avatar: "avatar"
            }
        }
        XCTAssertEqual(glyphs, ["icon:chats", "icon:user", "icon:settings", "avatar"], "“我的”用自己的头像作图标")
    }

    func testBottomBarItemHidesZeroAndEmptyBadges() {
        XCTAssertNil(V4BottomBarItem(id: "a", title: "A", icon: "chats", badge: 0).badgeText)
        XCTAssertNil(V4BottomBarItem(id: "a", title: "A", icon: "chats", badge: nil).badgeText)
        XCTAssertNil(V4BottomBarItem(id: "a", title: "A", glyph: .icon("chats"), badgeText: "").badgeText)
        XCTAssertEqual(V4BottomBarItem(id: "a", title: "A", icon: "chats", badge: 7).badgeText, "7")
    }

    func testShellIconsExistInIconTable() {
        let names = AppTab.allCases.compactMap(\.v4IconName)
            + V4PlusMenuEntry.allCases.map(\.iconName)
            + V4MineEntry.allCases.map(\.iconName)
            + ["plus", "next"]
        for name in names {
            XCTAssertNotNil(V4IconPaths.all[name], "缺少图标 \(name)")
        }
    }

    // MARK: “+”菜单

    func testPlusMenuFollowsPrototypeOrderIconsAndTargets() {
        XCTAssertEqual(V4PlusMenuEntry.allCases, [.newChat, .newGroup, .addFriend, .scan])
        XCTAssertEqual(V4PlusMenuEntry.allCases.map(\.iconName), ["pencil", "users", "user_plus", "scan"])
        XCTAssertEqual(
            V4PlusMenuEntry.allCases.map(\.accessibilityID),
            ["chats-plus-new-chat", "chats-plus-new-group", "chats-plus-add-friend", "chats-plus-scan"]
        )
        // 四项都在聊天 Tab 的导航栈里打开：新建聊天为 v4 选人页（011 T027），其余三项是现有页面。
        XCTAssertEqual(V4PlusMenuEntry.newChat.target, .push)
        XCTAssertEqual(V4PlusMenuEntry.newGroup.target, .push)
        XCTAssertEqual(V4PlusMenuEntry.addFriend.target, .push)
        XCTAssertEqual(V4PlusMenuEntry.scan.target, .push)
    }

    func testPlusMenuHidesNewGroupWithoutGroupSupport() {
        XCTAssertEqual(V4PlusMenuEntry.available(groupsEnabled: true), V4PlusMenuEntry.allCases)
        XCTAssertEqual(V4PlusMenuEntry.available(groupsEnabled: false), [.newChat, .addFriend, .scan])
    }

    func testPlusMenuTitlesLocalizedAndChineseOnlyInZhHans() {
        XCTAssertEqual(V4PlusMenuEntry.allCases.map(\.title), ["Nuevo chat", "Nuevo grupo", "Añadir amigo", "Escanear"])
        XCTAssertEqual(
            V4PlusMenuEntry.allCases.map { RedCodeL10n.string($0.titleKey, language: .simplifiedChinese) },
            ["新建聊天", "新建群组", "添加好友", "扫一扫"],
            "zh-Hans 与原型文案一致"
        )
        let keys = V4PlusMenuEntry.allCases.map(\.titleKey) + ["v4_menu_new", "v4_profile_edit", AppTab.settings.titleKey]
        for language in AppLanguage.selectable {
            for key in keys {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
                XCTAssertFalse(value.isEmpty)
                // 日语本身使用汉字，简体 / 繁體中文本身就是中文，不在此列。
                if language != .japanese, !language.isChinese {
                    XCTAssertFalse(Self.containsHan(value), "\(language) 的 \(key) 不应出现中文：\(value)")
                }
            }
        }
        // 英语与西语不同，确认各语言命中的是自己的资源而不是回退。
        XCTAssertEqual(RedCodeL10n.string("v4_menu_new_chat", language: .english), "New chat")
        XCTAssertEqual(RedCodeL10n.string("v4_menu_new_group", language: .german), "Neue Gruppe")
    }

    // MARK: 入口迁移

    func testEveryLegacyDiscoverEntryHasAHome() {
        // v3 DiscoverHomeView 只有两个入口：扫一扫、我的二维码。
        XCTAssertEqual(V4ShellEntryMigration.discover.map(\.legacyID), ["discover-scan", "discover-my-qr"])
        XCTAssertEqual(
            V4ShellEntryMigration.discover.map(\.location),
            [.chatsPlusMenu(.scan), .mine(.myQRCode)],
            "扫一扫进聊天页“+”菜单，我的二维码进“我的”页"
        )
        // 原型联系人页顶栏左侧也有扫一扫。
        XCTAssertEqual(V4ShellEntryMigration.discover[0].locations, [.chatsPlusMenu(.scan), .contactsTopBarScan])
        XCTAssertEqual(
            V4ShellEntryMigration.discover.flatMap(\.locations).map(\.accessibilityID),
            ["chats-plus-scan", "contacts.scan", "mine-my-qr-code"]
        )
        // 我的二维码在“我的”页有两处：顶栏左侧按钮与快捷操作。
        XCTAssertEqual(V4MineEntry.myQRCode.placement, .topBarLeading)
        XCTAssertTrue(V4MineEntry.quickActions.contains(.myQRCode))
        XCTAssertTrue(V4ShellEntryMigration.discover.allSatisfy { $0.origin == .discoverTab })
        // “发现”已不是 Tab，也不是路由。
        XCTAssertFalse(AppTab.allCases.map(\.rawValue).contains("discover"))
    }

    func testEveryLegacyMineEntryHasAHomeAndSettingsBecomesATab() {
        let mine = V4ShellEntryMigration.mine
        XCTAssertEqual(
            mine.map(\.legacyID),
            ["mine-profile", "mine-my-qr-code", "my_favorites", "account_security", "settings", "legal_user_agreement_title", "legal_privacy_policy_title"]
        )
        XCTAssertEqual(mine.first { $0.legacyID == "settings" }?.location, .tab(.settings))
        // “我的”页的每个入口都承接了至少一个 v3 入口，没有凭空多出的项。
        let targets = Set(V4ShellEntryMigration.all.compactMap { migration -> V4MineEntry? in
            if case let .mine(entry) = migration.location { return entry }
            return nil
        })
        XCTAssertEqual(targets, Set(V4MineEntry.allCases))
    }

    func testMigrationTableIsConsistent() {
        let all = V4ShellEntryMigration.all
        XCTAssertEqual(Set(all.map(\.id)).count, all.count, "入口登记重复")
        for migration in all {
            XCTAssertFalse(migration.locations.isEmpty, "\(migration.id) 没有归属")
            for location in migration.locations {
                XCTAssertTrue(AppTab.allCases.contains(location.tab))
                XCTAssertFalse(location.accessibilityID.isEmpty)
                switch location {
                case let .chatsPlusMenu(entry):
                    XCTAssertTrue(V4PlusMenuEntry.allCases.contains(entry))
                    XCTAssertEqual(location.tab, .chats)
                case .contactsTopBarScan:
                    XCTAssertEqual(location.tab, .contacts)
                case let .mine(entry):
                    XCTAssertTrue(V4MineEntry.allCases.contains(entry))
                    XCTAssertEqual(location.tab, .mine)
                case let .tab(tab):
                    XCTAssertEqual(location.tab, tab)
                }
            }
        }
    }

    // MARK: “我的”页

    func testMineEntriesPlacementAndIdentifiers() {
        XCTAssertEqual(V4MineEntry.myQRCode.placement, .topBarLeading)
        XCTAssertEqual(V4MineEntry.profile.placement, .hero)
        XCTAssertEqual(V4MineEntry.rows(inSection: 0), [.favorites, .accountSecurity])
        XCTAssertEqual(V4MineEntry.rows(inSection: 1), [.userAgreement, .privacyPolicy])
        XCTAssertEqual(V4MineEntry.quickActions, [.profile, .myQRCode])
        // 行都落在已声明的分组里。
        for entry in V4MineEntry.allCases {
            if case let .section(index) = entry.placement {
                XCTAssertLessThan(index, V4MineEntry.sectionCount)
            }
        }
        // v3 已有的两个标识保持不变（UI 测试沿用）。
        XCTAssertEqual(V4MineEntry.profile.accessibilityID, "mine-profile")
        XCTAssertEqual(V4MineEntry.myQRCode.accessibilityID, "mine-my-qr-code")
        XCTAssertEqual(
            V4MineEntry.allCases.map(\.title),
            ["Perfil", "Mi código QR", "Mis favoritos", "Cuenta y seguridad", "Acuerdo de usuario", "Política de privacidad"]
        )
    }

    func testMinePageHidesEntriesThatAreNotProvided() throws {
        func height(_ entries: Set<V4MineEntry>) throws -> Int {
            let view = V4MinePage(name: "Lucía Gómez", username: "lucia", avatar: V4Avatar(name: "Lucía Gómez", size: 96), entries: entries) { _ in }
                .frame(width: 390)
                .v4Theme(.light)
                .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            let renderer = ImageRenderer(content: view)
            renderer.scale = 1
            return try XCTUnwrap(renderer.cgImage).height
        }
        let full = try height(Set(V4MineEntry.allCases))
        let withoutFavorites = try height(Set(V4MineEntry.allCases).subtracting([.favorites]))
        let withoutSupport = try height(Set(V4MineEntry.allCases).subtracting([.userAgreement, .privacyPolicy]))
        XCTAssertEqual(full - withoutFavorites, 46, "少一行（行高 46）")
        XCTAssertLessThan(withoutSupport, withoutFavorites, "整组为空时连分组卡片一起隐藏")
    }

    func testSelfAvatarFallsBackToInitialsAndTracksAvatarChanges() async {
        let user = AuthUser(id: "u1", username: "lucia", nickname: "Lucía Gómez")
        let changed = AuthUser(id: "u1", username: "lucia", nickname: "Lucía Gómez", avatarObjectKey: "avatars/u1/2.png")
        XCTAssertEqual(V4SelfAvatarModel.loadKey(for: nil), "")
        XCTAssertNotEqual(V4SelfAvatarModel.loadKey(for: user), V4SelfAvatarModel.loadKey(for: changed), "换头像后重新加载")

        let model = V4SelfAvatarModel()
        // 没有媒体依赖 / 没有头像：不出图片，底栏与“我的”页用首字母头像。
        await model.load(user: user, media: nil)
        XCTAssertNil(model.image)
        let avatar = model.avatar(for: user, size: 24)
        XCTAssertEqual(avatar.size, 24)
        guard case let .initials(text, colorIndex) = avatar.content else {
            return XCTFail("应为首字母头像")
        }
        XCTAssertEqual(text, "LG")
        XCTAssertEqual(colorIndex, V4Avatar.colorIndex(for: "u1"), "按用户 id 稳定取色")
    }

    // MARK: 推送路由

    func testNotificationRoutesSwitchTabs() {
        XCTAssertEqual(
            V4ShellNotificationRoute.route(for: .friendRequests),
            V4ShellNotificationRoute(tab: .contacts, consumedByShell: true)
        )
        // 群邀请由联系人页读取后打开群邀请页，外壳不消费。
        XCTAssertEqual(
            V4ShellNotificationRoute.route(for: .groupInvitations),
            V4ShellNotificationRoute(tab: .contacts, consumedByShell: false)
        )
        // 会话由聊天页读取后打开聊天，外壳不消费。
        XCTAssertEqual(
            V4ShellNotificationRoute.route(for: .chat(roomID: "r1", roomType: .group, chatName: "Ventas", messageID: nil)),
            V4ShellNotificationRoute(tab: .chats, consumedByShell: false)
        )
    }

    // MARK: 外观偏好作用到外壳

    func testThemeModeDrivesPreferredColorScheme() {
        XCTAssertNil(V4ThemeMode.system.preferredColorScheme, "跟随系统时不干预状态栏")
        XCTAssertEqual(V4ThemeMode.light.preferredColorScheme, .light)
        XCTAssertEqual(V4ThemeMode.dark.preferredColorScheme, .dark)
    }

    func testAppearancePreferencesReachTheShell() throws {
        // 同一个外壳场景，只改外观偏好：主题模式改顶栏底色，主色改“+”菜单图标色，字号档改底栏文字。
        func render(_ configure: (V4AppearanceStore) -> Void) throws -> CGImage {
            UserDefaults.removeTestSuite(suiteName)
            let store = V4AppearanceStore(defaults: defaults)
            configure(store)
            let view = V4ShellSnapshotScene(scene: .chatsPlus)
                .v4AppAppearance(store)
                .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
                .environment(\.v4StaticRendering, true)
            let renderer = ImageRenderer(content: view)
            renderer.scale = 1
            renderer.isOpaque = true
            return try XCTUnwrap(renderer.cgImage)
        }
        let light = try V4TestPixels(render { $0.selectThemeMode(.light) })
        let dark = try V4TestPixels(render { $0.selectThemeMode(.dark) })
        let green = try V4TestPixels(render { $0.selectThemeMode(.light); $0.selectAccent("green") })
        let large = try V4TestPixels(render { $0.selectThemeMode(.light); $0.selectFontScale(.extraLarge) })

        // 状态栏区域（场景顶部 50pt）是顶栏底色：浅色近白，深色近黑。
        XCTAssertGreaterThan(light.luminance(x: 20, y: 20), 0.9)
        XCTAssertLessThan(dark.luminance(x: 20, y: 20), 0.2)

        // “+”菜单第一项图标所在区域：主色不同，像素不同；菜单之外的列表区域不受主色影响的部分保持一致。
        let iconArea = CGRect(x: 390 - 12 - 200 + 16, y: 50 + 54 + 6 + 11, width: 24, height: 24)
        XCTAssertGreaterThan(light.differingPixels(from: green, in: iconArea), 10, "主色应改变菜单图标颜色")
        XCTAssertGreaterThan(light.differingPixels(from: dark, in: iconArea), 10)

        // 字号档：底栏文字区域变化。
        let barLabels = CGRect(x: 21, y: 844 - 21 - 56, width: 390 - 42, height: 56)
        XCTAssertGreaterThan(light.differingPixels(from: large, in: barLabels), 10, "字号档应作用到底栏文字")
    }

    func testShellMetricsReserveRoomForFloatingBar() {
        XCTAssertEqual(V4ShellMetrics.bottomClearance, 96)
        XCTAssertGreaterThanOrEqual(V4ShellMetrics.bottomClearance, V4BottomBar<AppTab>.barHeight + V4BottomBar<AppTab>.dockInset)
        // 无 Home 指示条：全部由根页补；有 34pt 底部安全区：只补差值；键盘弹出（安全区很大）时不再补。
        XCTAssertEqual(V4ShellMetrics.rootInset(safeAreaBottom: 0), 96)
        XCTAssertEqual(V4ShellMetrics.rootInset(safeAreaBottom: 34), 62)
        XCTAssertEqual(V4ShellMetrics.rootInset(safeAreaBottom: 336), 0)
        XCTAssertEqual(V4ShellMetrics.rootInset(safeAreaBottom: -5), 96)
    }

    // MARK: 底栏只在 Tab 根页显示

    func testPushedSubpagesHideTheBottomBar() throws {
        // 用偏好值上色再读像素：带返回的子页顶栏声明隐藏底栏，没有返回的（根页用法）不声明。
        func declaresHidden<V: View>(_ view: V) throws -> Bool {
            let probe = view
                .frame(width: 200, height: 60)
                .overlayPreferenceValue(RedCodeHidesBottomNavigationKey.self) { hidden in
                    (hidden ? Color.red : Color.green).frame(width: 200, height: 60)
                }
            let renderer = ImageRenderer(content: probe)
            renderer.scale = 1
            let pixels = try V4TestPixels(XCTUnwrap(renderer.cgImage))
            let color = pixels.rgba(x: 100, y: 30)
            return color.r > 0.6 && color.g < 0.4
        }
        // v4 子页外框（`V4ContactsSubpage`，设置 / 联系人 / 扫码结果等子页共用）声明隐藏底栏。
        XCTAssertTrue(try declaresHidden(V4ContactsSubpage(title: "Perfil", onBack: {}, trailing: { EmptyView() }) { Color.clear }))
        XCTAssertTrue(try declaresHidden(Color.clear.redCodeHidesBottomNavigation()))
        XCTAssertFalse(try declaresHidden(Color.clear))
    }

    func testHiddenBarIsNotDrawn() throws {
        func render(hidden: Bool) throws -> V4TestPixels {
            let view = V4ShellFrame(
                selection: .constant(AppTab.chats),
                badgeCounts: [:],
                selfAvatar: V4Avatar(name: "Lucía Gómez", size: 24),
                barHidden: hidden,
                plusMenuPresented: .constant(false),
                plusMenuEntries: V4PlusMenuEntry.allCases,
                onPlusMenuEntry: { _ in }
            ) {
                Color.white
            }
            .frame(width: 390, height: 300)
            .v4Theme(.light)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            let renderer = ImageRenderer(content: view)
            renderer.scale = 1
            renderer.isOpaque = true
            return try V4TestPixels(XCTUnwrap(renderer.cgImage))
        }
        let shown = try render(hidden: false)
        let hidden = try render(hidden: true)
        let barArea = CGRect(x: 21, y: 300 - 21 - 56, width: 390 - 42, height: 56)
        XCTAssertGreaterThan(shown.differingPixels(from: hidden, in: barArea), 500)
        // 隐藏后整块是内容底色。
        XCTAssertEqual(hidden.differingPixels(from: hidden, in: barArea), 0)
        XCTAssertGreaterThan(hidden.luminance(x: 60, y: 300 - 21 - 28), 0.98)
    }
}

/// 读 `CGImage` 像素（左上角为原点，单位为像素）。
struct V4TestPixels {
    let width: Int
    let height: Int
    private let data: [UInt8]

    init(_ image: CGImage) throws {
        width = image.width
        height = image.height
        var buffer = [UInt8](repeating: 0, count: width * height * 4)
        let context = try XCTUnwrap(CGContext(
            data: &buffer,
            width: width,
            height: height,
            bitsPerComponent: 8,
            bytesPerRow: width * 4,
            space: CGColorSpace(name: CGColorSpace.sRGB)!,
            bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ))
        context.draw(image, in: CGRect(x: 0, y: 0, width: width, height: height))
        data = buffer
    }

    func rgba(x: Int, y: Int) -> (r: Double, g: Double, b: Double, a: Double) {
        let index = (min(max(y, 0), height - 1) * width + min(max(x, 0), width - 1)) * 4
        return (Double(data[index]) / 255, Double(data[index + 1]) / 255, Double(data[index + 2]) / 255, Double(data[index + 3]) / 255)
    }

    func luminance(x: Int, y: Int) -> Double {
        let color = rgba(x: x, y: y)
        return 0.2126 * color.r + 0.7152 * color.g + 0.0722 * color.b
    }

    /// 区域内任一通道差值超过 16/255 的像素数。
    func differingPixels(from other: V4TestPixels, in rect: CGRect) -> Int {
        guard width == other.width, height == other.height else { return Int.max }
        var count = 0
        for y in max(Int(rect.minY), 0)..<min(Int(rect.maxY), height) {
            for x in max(Int(rect.minX), 0)..<min(Int(rect.maxX), width) {
                let index = (y * width + x) * 4
                for channel in 0..<3 where abs(Int(data[index + channel]) - Int(other.data[index + channel])) > 16 {
                    count += 1
                    break
                }
            }
        }
        return count
    }
}
