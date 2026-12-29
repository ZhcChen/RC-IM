import XCTest
import GameController

/// 021：iPad 分栏（FR-010～015）。只在 iPad 模拟器运行，iPhone 上跳过。
/// iPadOS 默认“窗口化 App”，新装的 App 以半屏窗口打开：先经 SpringBoard 窗口控件“缩放”铺满。
final class RedCodeIMIPadUITests: XCTestCase {
    private var app: XCUIApplication!
    private var springboard: XCUIApplication { XCUIApplication(bundleIdentifier: "com.apple.springboard") }

    override func setUpWithError() throws {
        continueAfterFailure = false
        guard UIDevice.current.userInterfaceIdiom == .pad else {
            throw XCTSkip("仅 iPad 运行")
        }
        XCUIDevice.shared.orientation = .portrait
        app = XCUIApplication()
        app.launchEnvironment["RED_CODE_UI_TESTING"] = "1"
    }

    override func tearDownWithError() throws {
        XCUIDevice.shared.orientation = .portrait
        app = nil
    }

    func testListOpensChatInRightPaneAndSurvivesRotation() throws {
        launchFixture()
        XCTAssertTrue(element("split-placeholder").waitForExistence(timeout: 8), "宽窗口为分栏，右栏显示占位")
        shot("ipad-01-split-placeholder")

        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let input = element("chat.composer.input")
        if !input.waitForExistence(timeout: 5), row.exists { row.tap() }
        XCTAssertTrue(input.waitForExistence(timeout: 5), "会话在右栏打开")
        XCTAssertFalse(app.buttons["chat-back"].exists, "右栏聊天页不显示返回列表")
        XCTAssertTrue(row.isHittable, "左栏会话列表仍可见")
        XCTAssertTrue(row.isSelected, "当前会话行高亮")
        XCTAssertFalse(element("split-placeholder").exists)
        shot("ipad-02-split-chat-portrait")

        input.tap()
        input.typeText("iPad split message")
        element("chat.composer.send").tap()
        let sent = app.descendants(matching: .any)
            .matching(NSPredicate(format: "label CONTAINS %@", "iPad split message")).firstMatch
        XCTAssertTrue(sent.waitForExistence(timeout: 5), "右栏可正常发送")

        XCUIDevice.shared.orientation = .landscapeLeft
        XCTAssertTrue(sent.waitForExistence(timeout: 5), "横屏后会话与消息保留")
        XCTAssertTrue(row.isHittable, "横屏仍为分栏")
        shot("ipad-03-split-chat-landscape")
    }

    func testSearchAndContactsOpenChatInRightPane() throws {
        launchFixture()
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8))

        // 全局搜索：结果在右栏打开，左栏停留在搜索页。
        element("chat-search").tap()
        let search = app.textFields["global-search-input"]
        XCTAssertTrue(search.waitForExistence(timeout: 5))
        search.tap()
        search.typeText("Ali")
        let hit = element("global-search-chat-ui-room")
        XCTAssertTrue(hit.waitForExistence(timeout: 5))
        hit.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 5), "搜索结果在右栏打开")
        XCTAssertFalse(app.buttons["chat-back"].exists)
        XCTAssertTrue(search.exists, "左栏仍在搜索页")
        shot("ipad-04-search-opens-right")

        // 联系人 → 资料 → 发消息：私聊在右栏打开（重新启动：搜索页是推入页，没有底部 Tab 栏）。
        app.terminate()
        launchFixture()
        let contactsTab = element("bottom-tab-contacts")
        XCTAssertTrue(contactsTab.waitForExistence(timeout: 8))
        contactsTab.tap()
        let contact = element("contact-row-alice")
        XCTAssertTrue(contact.waitForExistence(timeout: 8))
        contact.tap()
        let message = element("contact-profile-message")
        if !message.waitForExistence(timeout: 6) { dumpTree("ipad-debug-contact") ; shot("ipad-debug-contact") }
        XCTAssertTrue(message.exists)
        message.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 6), "联系人发消息在右栏打开")
        XCTAssertFalse(app.buttons["chat-back"].exists)
        XCTAssertTrue(message.exists, "左栏仍在联系人资料页")
        shot("ipad-05-contacts-opens-right")
    }

    /// FR-014：拖窗口右下角缩窄到手机布局，当前会话推入聊天 Tab；再放宽回到分栏，会话回到右栏。
    func testResizingWindowKeepsCurrentChat() throws {
        launchFixture()
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let input = element("chat.composer.input")
        if !input.waitForExistence(timeout: 5), row.exists { row.tap() }
        XCTAssertTrue(input.waitForExistence(timeout: 5))

        resizeWindow(toWidth: 480)
        XCTAssertTrue(app.buttons["chat-back"].waitForExistence(timeout: 6), "窄窗口为手机布局，会话推入并显示返回")
        XCTAssertTrue(input.exists)
        shot("ipad-06-narrow-keeps-chat")

        maximizeWindow()
        XCTAssertTrue(row.waitForExistence(timeout: 6))
        XCTAssertTrue(input.waitForExistence(timeout: 6), "放宽后会话回到右栏")
        XCTAssertFalse(app.buttons["chat-back"].exists, "分栏右栏不显示返回")
        XCTAssertTrue(row.isSelected)
        shot("ipad-07-wide-restores-split")
    }

    /// FR-015：横屏分栏下右栏的长按菜单、媒体查看器、删除确认面板位置正常（截图核对）。
    func testOverlaysInSplitLandscape() throws {
        XCUIDevice.shared.orientation = .landscapeLeft
        app.launchEnvironment["RED_CODE_UI_TESTING_IMAGE"] = "1"
        launchFixture()
        openFixtureRoomInPane()

        let own = element("chat.message.ui-message-2")
        XCTAssertTrue(own.waitForExistence(timeout: 5))
        own.press(forDuration: 0.8)
        XCTAssertTrue(element("message-action-reply").waitForExistence(timeout: 5), "右栏长按菜单")
        shot("ipad-08-landscape-message-menu")
        // 选“回复”关闭菜单（菜单只盖右栏，左栏仍可见）。
        XCTAssertTrue(element("chat.row.ui-room").isHittable, "菜单只盖右栏")
        element("message-action-reply").tap()
        sleep(1)

        let image = element("chat.message.ui-image-1")
        XCTAssertTrue(image.waitForExistence(timeout: 5))
        sleep(1)
        image.tap()
        let more = element("media.preview.more")
        if !more.waitForExistence(timeout: 6) { dumpTree("ipad-debug-media"); shot("ipad-debug-media") }
        XCTAssertTrue(more.exists, "媒体查看器打开")
        shot("ipad-09-landscape-media-viewer")
        sleep(1)
        more.tap()
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label IN %@", Self.deleteTitles)).firstMatch
        if !delete.waitForExistence(timeout: 4) { dumpTree("ipad-debug-media-more"); shot("ipad-debug-media-more") }
        XCTAssertTrue(delete.exists, "媒体查看器“更多”菜单有删除")
        shot("ipad-10-landscape-media-more")
        delete.tap()
        XCTAssertTrue(element("chat-delete-confirm").waitForExistence(timeout: 6), "删除确认面板")
        shot("ipad-11-landscape-delete-confirm")
        element("confirm-cancel").tap()
    }

    /// FR-012：删除右栏当前会话后右栏回到占位。
    func testDeletingOpenChatReturnsToPlaceholder() throws {
        launchFixture()
        openFixtureRoomInPane()
        let row = app.buttons["chat.row.ui-room"]
        row.swipeLeft()
        let delete = app.buttons.matching(NSPredicate(format: "label IN %@", Self.deleteTitles)).firstMatch
        if !delete.waitForExistence(timeout: 4) { dumpTree("ipad-debug-swipe"); shot("ipad-debug-swipe") }
        XCTAssertTrue(delete.exists, "左滑删除")
        delete.tap()
        let ok = element("confirm-ok")
        XCTAssertTrue(ok.waitForExistence(timeout: 5), "删除确认")
        shot("ipad-12-delete-chat-confirm")
        ok.tap()
        XCTAssertTrue(element("split-placeholder").waitForExistence(timeout: 8), "删除后右栏回到占位")
        XCTAssertFalse(element("chat.composer.input").exists)
        shot("ipad-13-deleted-placeholder")
    }

    /// FR-020：连接外接键盘时回车发送、空内容回车不发送（Shift+回车换行无法用 XCUITest 模拟修饰键，见单测）。
    func testHardwareReturnSends() throws {
        // 模拟器里测试进程拿不到 GCKeyboard：用 DEBUG 启动参数让 App 视为已连接外接键盘（回车判定逻辑是真实的）。
        launchFixture(extraArguments: ["--redcode-ui-testing-hardware-keyboard"])
        openFixtureRoomInPane()
        let input = element("chat.composer.input")
        input.tap()
        input.typeText("\n")
        sleep(1)
        XCTAssertEqual((input.value as? String)?.contains("\n"), false, "空内容回车不插入空行")
        input.typeText("kbd-line-1")
        input.typeText("\n")
        let sent = app.descendants(matching: .any)
            .matching(NSPredicate(format: "identifier BEGINSWITH %@ AND label CONTAINS %@", "chat.message.", "kbd-line-1")).firstMatch
        if !sent.waitForExistence(timeout: 8) { dumpTree("ipad-debug-return"); shot("ipad-debug-return") }
        XCTAssertTrue(sent.exists, "回车发送（消息气泡出现）")
        XCTAssertFalse(((input.value as? String) ?? "").contains("kbd-line"), "发送后输入框清空")
        shot("ipad-14-return-sent")
    }

    /// FR-020：⌘F 打开全局搜索、⌘N 打开新建聊天、Esc 关闭长按菜单。
    /// 需要模拟器已连接硬件键盘（DeviceHub“连接硬件键盘”）；本机 DeviceHub 下按键派发不稳定，默认跳过，
    /// 设 `TEST_RUNNER_REDCODE_UITEST_HW_KEYBOARD=1` 才运行。
    func testKeyboardShortcuts() throws {
        guard ProcessInfo.processInfo.environment["REDCODE_UITEST_HW_KEYBOARD"] == "1" else {
            throw XCTSkip("未声明已连接硬件键盘（REDCODE_UITEST_HW_KEYBOARD=1），跳过快捷键用例")
        }
        launchFixture()
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8))
        focusApp()
        app.typeKey("f", modifierFlags: .command)
        if !app.textFields["global-search-input"].waitForExistence(timeout: 5) { dumpTree("ipad-debug-cmdf"); shot("ipad-debug-cmdf") }
        XCTAssertTrue(app.textFields["global-search-input"].exists, "⌘F 打开全局搜索")
        shot("ipad-15-cmd-f-search")

        app.terminate()
        launchFixture()
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8))
        focusApp()
        app.typeKey("n", modifierFlags: .command)
        XCTAssertTrue(element("new-chat-cancel").waitForExistence(timeout: 5), "⌘N 打开新建聊天")
        shot("ipad-16-cmd-n-new-chat")

        app.terminate()
        launchFixture()
        openFixtureRoomInPane()
        let own = element("chat.message.ui-message-2")
        XCTAssertTrue(own.waitForExistence(timeout: 5))
        own.press(forDuration: 0.8)
        let reply = element("message-action-reply")
        XCTAssertTrue(reply.waitForExistence(timeout: 5))
        sleep(1)
        app.typeKey(XCUIKeyboardKey.escape, modifierFlags: [])
        XCTAssertTrue(waitGone(reply), "Esc 关闭长按菜单")
    }

    /// FR-020：Esc 关闭会话列表行的长按菜单（`V4Overlays` 的通用面板）。
    func testEscapeClosesRowMenu() throws {
        guard ProcessInfo.processInfo.environment["REDCODE_UITEST_HW_KEYBOARD"] == "1" else {
            throw XCTSkip("未声明已连接硬件键盘（REDCODE_UITEST_HW_KEYBOARD=1），跳过快捷键用例")
        }
        launchFixture()
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.press(forDuration: 1.0)
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label IN %@", Self.deleteTitles)).firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 5), "长按会话行弹出菜单")
        sleep(1)
        app.typeKey(XCUIKeyboardKey.escape, modifierFlags: [])
        XCTAssertTrue(waitGone(delete), "Esc 关闭会话行菜单")
    }

    /// 模拟器里 App 内没有任何焦点时快捷键不派发（实测）：先打开会话并点输入框。
    private func focusApp() {
        openFixtureRoomInPane()
        element("chat.composer.input").tap()
    }

    private func waitGone(_ element: XCUIElement) -> Bool {
        let gone = expectation(for: NSPredicate(format: "exists == false"), evaluatedWith: element)
        return XCTWaiter.wait(for: [gone], timeout: 4) == .completed
    }

    /// FR-021 回归：会话行加了右键层后，长按仍弹出会话菜单。
    func testRowLongPressMenuStillWorks() throws {
        launchFixture()
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.press(forDuration: 1.0)
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label IN %@", Self.deleteTitles)).firstMatch
        if !delete.waitForExistence(timeout: 5) { dumpTree("ipad-debug-row-menu"); shot("ipad-debug-row-menu") }
        XCTAssertTrue(delete.exists, "长按会话行弹出菜单")
        shot("ipad-17-row-long-press-menu")
    }

    /// FR-030（T031）：合成文件 provider 走 `handleDroppedProviders`，待发送区出现该文件。不覆盖真实拖放手势。
    func testDroppedFileProviderEntersPendingAttachments() throws {
        app.launchEnvironment["RED_CODE_UI_TESTING_DROP_FILE"] = "1"
        launchFixture()
        openFixtureRoomInPane()
        let chip = app.staticTexts["drop-test.pdf"]
        if !chip.waitForExistence(timeout: 8) { dumpTree("ipad-debug-drop"); shot("ipad-debug-drop") }
        XCTAssertTrue(chip.exists, "拖入的文件进入待发送区并保留原名")
        shot("ipad-18-dropped-file-pending")
    }

    /// T004：iPad 登录页竖屏 / 横屏铺满、可见（L1 截图）。
    func testLoginPagePortraitAndLandscape() throws {
        app.launchArguments = ["--redcode-ui-testing-auth-fixture"]
        app.launch()
        maximizeWindow()
        let submit = app.buttons["auth.submit"]
        XCTAssertTrue(submit.waitForExistence(timeout: 10), "登录页")
        XCTAssertTrue(submit.isHittable)
        shot("ipad-18-login-portrait")
        XCUIDevice.shared.orientation = .landscapeLeft
        sleep(1)
        XCTAssertTrue(submit.waitForExistence(timeout: 5))
        XCTAssertTrue(submit.isHittable, "横屏登录按钮可点")
        shot("ipad-19-login-landscape")
    }

    /// T040：13 英寸 iPad 商店截图（竖屏）。
    ///
    /// 测试不接触任何凭据：先在目标模拟器里手动登录测试账号，再设 `REDCODE_STORE_SHOTS=1`（TEST_RUNNER_ 前缀）运行；
    /// 未设或未登录则跳过。曾用剪贴板传密码，发现会经模拟器剪贴板同步到宿主 Mac，已弃用。
    /// 可选 `REDCODE_STORE_LANG`（如 es）指定界面语言。
    func testStoreScreenshots13Inch() throws {
        let env = ProcessInfo.processInfo.environment
        guard env["REDCODE_STORE_SHOTS"] == "1" else {
            throw XCTSkip("未开启商店截图")
        }
        app.launchEnvironment["RED_CODE_UI_TESTING"] = nil
        if let lang = env["REDCODE_STORE_LANG"], !lang.isEmpty {
            app.launchArguments = ["-AppleLanguages", "(\(lang))", "-AppleLocale", lang]
        }
        app.launch()
        maximizeWindow()
        let chatsTab = element("bottom-tab-chats")
        guard chatsTab.waitForExistence(timeout: 20) else {
            throw XCTSkip("模拟器未登录测试账号，请先手动登录")
        }
        allowNotificationsIfAsked()
        // 系统“保存密码？”弹窗（手动登录后可能残留）：选“以后”。
        let notNowTitles = ["Ahora no", "Not Now", "以后", "以後", "Plus tard", "Nicht jetzt", "後で", "Не сейчас", "अभी नहीं"]
        for target in [app, springboard] as [XCUIApplication] {
            let notNow = target.buttons.matching(NSPredicate(format: "label IN %@", notNowTitles)).firstMatch
            if notNow.waitForExistence(timeout: 3) { notNow.tap() }
        }
        sleep(4)
        shot("store-13-01-chats")

        let firstRow = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'")).firstMatch
        XCTAssertTrue(firstRow.waitForExistence(timeout: 10), "会话列表有会话")
        firstRow.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 10), "右栏打开聊天")
        sleep(3)
        shot("store-13-02-chat")

        element("bottom-tab-contacts").tap()
        sleep(3)
        shot("store-13-03-contacts")

        element("bottom-tab-settings").tap()
        sleep(3)
        shot("store-13-04-settings")
        element("bottom-tab-chats").tap()
    }

    // MARK: - 辅助

    /// 模拟器系统语言不固定，按各语言“删除”文案找。
    private static let deleteTitles = ["删除", "刪除", "Eliminar", "Delete", "Supprimer", "Löschen", "削除", "Удалить", "हटाएं"]

    private func openFixtureRoomInPane() {
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let input = element("chat.composer.input")
        if !input.waitForExistence(timeout: 5), row.exists { row.tap() }
        XCTAssertTrue(input.waitForExistence(timeout: 5), "会话在右栏打开")
    }

    private func launchFixture(extraArguments: [String] = []) {
        app.launchArguments = ["--redcode-ui-testing-chat-fixture"] + extraArguments
        app.launch()
        maximizeWindow()
        allowNotificationsIfAsked()
    }

    /// 窗口化模式下把 App 窗口铺满屏幕（已铺满或没有窗口控件时不做任何事）。
    private func maximizeWindow() {
        let controls = springboard.buttons["window-controls:com.imchatly.redcodeim"]
        guard controls.waitForExistence(timeout: 3) else { return }
        let screenWidth = springboard.windows.firstMatch.frame.width
        let windowWidth = app.windows.firstMatch.frame.width
        guard screenWidth > 0, windowWidth < screenWidth - 1 else { return }
        controls.tap()
        let zoom = springboard.buttons["Zoom-button"]
        if zoom.waitForExistence(timeout: 3) { zoom.tap() }
        _ = app.windows.firstMatch.waitForExistence(timeout: 2)
        sleep(1)
    }

    /// 拖动窗口右下角（缩放把手）改变窗口宽度。
    private func resizeWindow(toWidth width: CGFloat) {
        let frame = app.windows.firstMatch.frame
        let origin = springboard.coordinate(withNormalizedOffset: .zero)
        let start = origin.withOffset(CGVector(dx: frame.maxX - 6, dy: frame.maxY - 6))
        let end = origin.withOffset(CGVector(dx: frame.minX + width, dy: frame.maxY - 6))
        start.press(forDuration: 0.6, thenDragTo: end)
        sleep(2)
    }

    private func allowNotificationsIfAsked() {
        let alert = springboard.alerts.firstMatch
        guard alert.waitForExistence(timeout: 3) else { return }
        for label in ["允许", "Allow", "Permitir"] where alert.buttons[label].exists {
            alert.buttons[label].tap()
            return
        }
    }

    private func dumpTree(_ name: String) {
        guard let dir = ProcessInfo.processInfo.environment["REDCODE_UITEST_SHOTS"], !dir.isEmpty else { return }
        try? app.debugDescription.write(toFile: "\(dir)/\(name).txt", atomically: true, encoding: .utf8)
    }

    private func element(_ id: String) -> XCUIElement {
        app.descendants(matching: .any)[id].firstMatch
    }

    private func shot(_ name: String) {
        let screenshot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: screenshot)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        if let dir = ProcessInfo.processInfo.environment["REDCODE_UITEST_SHOTS"], !dir.isEmpty {
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? screenshot.pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(name).png"))
        }
    }
}
