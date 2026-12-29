import XCTest

final class RedCodeIMUITests: XCTestCase {
    private var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = false
        app = XCUIApplication()
        app.launchEnvironment["RED_CODE_UI_TESTING"] = "1"
        addUIInterruptionMonitor(withDescription: "Notification Permission") { alert in
            if alert.buttons["允许"].exists {
                alert.buttons["允许"].tap()
                return true
            }
            if alert.buttons["Allow"].exists {
                alert.buttons["Allow"].tap()
                return true
            }
            return false
        }
    }

    override func tearDownWithError() throws {
        app = nil
    }

    /// 011 T053：按 v4 无障碍标识定位（v4 无导航栏、默认西语界面，不再按“聊天”导航栏与中文文案查找）。
    func testChatFixtureOpensDetailAndSendsTextMessage() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])

        XCTAssertTrue(element("bottom-tab-chats").waitForExistence(timeout: 10), "进入 v4 主界面")

        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()

        // 刚启动时列表还在刷新，第一次点按可能落空：没进会话就再点一次。
        if !app.buttons["chat-back"].waitForExistence(timeout: 5), row.exists { row.tap() }
        XCTAssertTrue(app.buttons["chat-back"].waitForExistence(timeout: 5), "进入 v4 会话页")
        let fixtureMessage = app.descendants(matching: .any)
            .matching(NSPredicate(format: "label CONTAINS %@", "你好，iOS UI test")).firstMatch
        XCTAssertTrue(fixtureMessage.waitForExistence(timeout: 5), "夹具消息可见")

        let messageInput = element("chat.composer.input")
        XCTAssertTrue(messageInput.waitForExistence(timeout: 5), "未找到聊天输入框")
        messageInput.tap()
        messageInput.typeText("UI test sent message")

        let sendButton = element("chat.composer.send")
        XCTAssertTrue(sendButton.waitForExistence(timeout: 5))
        sendButton.tap()

        let sent = app.descendants(matching: .any)
            .matching(NSPredicate(format: "label CONTAINS %@", "UI test sent message")).firstMatch
        XCTAssertTrue(sent.waitForExistence(timeout: 5), "发送的消息出现在时间线")
    }

    /// 011 T053：v4 登录页没有导航栏，“登录”按钮常驻可点；未勾选协议时点登录弹出协议确认面板、停留在登录页，
    /// 在面板里“同意并继续”后完成登录进入主界面。勾选协议（夹具自动同意）时直接登录。
    func testAuthRequiresAgreementAndLogsInWithFixture() throws {
        launch(with: ["--redcode-ui-testing-auth-fixture"])

        fillLoginForm()

        let submitButton = app.buttons["auth.submit"]
        XCTAssertTrue(submitButton.waitForExistence(timeout: 5))
        submitButton.tap()
        let agree = element("auth.terms-prompt.agree")
        if !agree.waitForExistence(timeout: 5) { dumpTree("t053-terms-prompt") }
        XCTAssertTrue(agree.exists, "未同意协议时弹出协议确认面板")
        XCTAssertFalse(element("bottom-tab-chats").exists, "未同意协议不能登录")
        agree.tap()
        XCTAssertTrue(element("bottom-tab-chats").waitForExistence(timeout: 10), "同意协议后完成登录")

        app.terminate()
        launch(
            with: ["--redcode-ui-testing-auth-fixture"],
            environment: ["RED_CODE_UI_TESTING_AUTH_AUTO_AGREE": "1"]
        )
        fillLoginForm()

        let agreedSubmitButton = app.buttons["auth.submit"]
        XCTAssertTrue(agreedSubmitButton.waitForExistence(timeout: 5))
        XCTAssertTrue(agreedSubmitButton.isEnabled)
        agreedSubmitButton.tap()
        XCTAssertFalse(element("auth.terms-prompt.agree").waitForExistence(timeout: 2), "已同意协议不再弹面板")
        XCTAssertTrue(element("bottom-tab-chats").waitForExistence(timeout: 10))
    }

    /// 011 T043：使用中被动退出（刷新被拒：403 封禁 / 404 删号 / 401 被踢或设备被移除）回到登录页时，
    /// 顶部提示条必须说明原因（之前被 `AppRootView` 的 `authEntryModel.reset()` 清空）。
    func testPassiveSessionEndShowsReasonOnLoginPage() throws {
        for (status, name) in [("403", "banned"), ("404", "deleted"), ("401", "revoked")] {
            launch(
                with: ["--redcode-ui-testing-chat-fixture"],
                environment: [
                    "RED_CODE_UI_TESTING_REFRESH_STATUS": status,
                    "RED_CODE_UI_TESTING_SESSION_END_AFTER": "8",
                ]
            )
            XCTAssertTrue(app.descendants(matching: .any)["bottom-tab-chats"].firstMatch.waitForExistence(timeout: 10), "先进入主界面（\(name)）")
            XCTAssertTrue(app.buttons["auth.submit"].waitForExistence(timeout: 15), "被动退出后回到登录页（\(name)）")
            let banner = app.descendants(matching: .any)["auth.error"].firstMatch
            let shown = banner.waitForExistence(timeout: 5)
            saveScreenshot("t043-passive-logout-\(name)")
            XCTAssertTrue(shown, "登录页应显示被动退出原因（\(name)）")
            XCTAssertFalse(banner.label.isEmpty)
            app.terminate()
        }
    }

    /// 011 T043：手动退出登录回到登录页时不显示任何原因提示。
    func testManualLogoutShowsNoReason() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        let settingsTab = app.descendants(matching: .any)["bottom-tab-settings"].firstMatch
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 10))
        settingsTab.tap()
        let logout = app.descendants(matching: .any)["logout"].firstMatch
        XCTAssertTrue(logout.waitForExistence(timeout: 5))
        for _ in 0..<6 where !logout.isHittable {
            app.swipeUp()
        }
        logout.tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons.element(boundBy: alert.buttons.count - 1).tap()
        XCTAssertTrue(app.buttons["auth.submit"].waitForExistence(timeout: 15))
        sleep(1)
        saveScreenshot("t043-manual-logout")
        XCTAssertFalse(app.descendants(matching: .any)["auth.error"].exists, "手动退出不应显示原因提示")
    }

    /// 011 T043：本机数据库打不开时显示本地化启动错误页（不再闪退），“重试”成功后进入登录页。
    func testStartupFailureShowsErrorPageAndRetryRecovers() throws {
        launch(
            with: ["--redcode-ui-testing-auth-fixture"],
            environment: ["RED_CODE_UI_TESTING_STARTUP_FAILURES": "1"]
        )
        let retry = app.descendants(matching: .any)["startup.error.retry"].firstMatch
        XCTAssertTrue(retry.waitForExistence(timeout: 10), "启动失败应显示错误页而不是闪退")
        XCTAssertTrue(app.staticTexts["startup.error.title"].exists)
        XCTAssertTrue(app.staticTexts["startup.error.detail"].exists)
        XCTAssertFalse(app.staticTexts["startup.error.title"].label.hasPrefix("startup_"), "标题应为本地化文案")
        saveScreenshot("t043-startup-error")
        retry.tap()
        XCTAssertTrue(app.buttons["auth.submit"].waitForExistence(timeout: 10), "重试成功后进入登录页")
        saveScreenshot("t043-startup-retry-ok")
    }

    /// 011 T043：前台收到 `friend_request_update` 时联系人 Tab 角标实时出现（不用重进页面）。
    func testFriendRequestUpdateRefreshesContactsBadge() throws {
        launch(
            with: ["--redcode-ui-testing-chat-fixture"],
            environment: ["RED_CODE_UI_TESTING_FRIEND_REQUEST_AFTER": "8"]
        )
        let contactsTab = app.descendants(matching: .any)["bottom-tab-contacts"].firstMatch
        XCTAssertTrue(contactsTab.waitForExistence(timeout: 10))
        XCTAssertEqual("\(contactsTab.value ?? "")", "", "事件到达前没有待处理申请")
        saveScreenshot("t043-friend-request-before")
        let deadline = Date().addingTimeInterval(20)
        while "\(contactsTab.value ?? "")" != "1", Date() < deadline {
            sleep(1)
        }
        XCTAssertEqual("\(contactsTab.value ?? "")", "1", "收到 friend_request_update 后角标应实时变为 1")
        saveScreenshot("t043-friend-request-after")
    }

    /// 截图写到仓库 `.claude/scratch/t043/`（模拟器进程可直接写宿主路径），同时附到测试结果。
    private func saveScreenshot(_ name: String) {
        let shot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: shot)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        let dir = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .appendingPathComponent(".claude/scratch/t043", isDirectory: true)
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        try? shot.pngRepresentation.write(to: dir.appendingPathComponent("\(name).png"))
    }

    // MARK: - 011 T048（夹具：私聊 Alice，好友 alice；不连真实后端）

    /// 截图目录：xcodebuild 传 `TEST_RUNNER_T048_OUT`；未设置时只作为测试附件。
    private func t048Shot(_ name: String) {
        let shot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: shot)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        if let dir = ProcessInfo.processInfo.environment["T048_OUT"], !dir.isEmpty {
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? shot.pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(name).png"))
        }
    }

    private func element(_ id: String) -> XCUIElement {
        app.descendants(matching: .any)[id].firstMatch
    }

    private func scrollTo(_ target: XCUIElement, maxSwipes: Int = 6) {
        var count = 0
        while !(target.exists && target.isHittable), count < maxSwipes {
            app.swipeUp()
            count += 1
        }
    }

    private func openFixtureChat() {
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let message = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS 'iOS UI test'")).firstMatch
        if !message.waitForExistence(timeout: 8) { t048Shot("debug-open-chat") }
        XCTAssertTrue(message.exists)
    }

    /// 私聊信息页：用户名、删除聊天（含“同时为对方删除”勾选）、删除好友、拉黑（v4 确认面板）、举报（进入举报页，不提交）。
    func testT048PrivateChatInfoPeerActions() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        openFixtureChat()
        let info = element("chat-actions-more")
        XCTAssertTrue(info.waitForExistence(timeout: 5))
        info.tap()
        XCTAssertTrue(element("chat-info-profile").waitForExistence(timeout: 5))
        XCTAssertTrue(element("chat-info-username").waitForExistence(timeout: 5), "用户名行")
        t048Shot("01-chat-info-top")

        let deleteChat = element("chat-info-delete-chat")
        scrollTo(deleteChat)
        XCTAssertTrue(deleteChat.exists)
        XCTAssertTrue(element("chat-info-delete-friend").exists)
        XCTAssertTrue(element("chat-info-block").exists)
        XCTAssertTrue(element("chat-info-report").exists)
        t048Shot("02-chat-info-actions")

        deleteChat.tap()
        if !element("confirm-cancel").waitForExistence(timeout: 4) { t048Shot("debug-delete-chat") }
        let checkbox = element("confirm-checkbox")
        XCTAssertTrue(checkbox.waitForExistence(timeout: 3), "私聊删除可勾选同时为对方删除")
        checkbox.tap()
        t048Shot("03-delete-chat-confirm")
        element("confirm-cancel").tap()

        let block = element("chat-info-block")
        scrollTo(block)
        block.tap()
        XCTAssertTrue(element("confirm-cancel").waitForExistence(timeout: 4), "拉黑确认面板")
        t048Shot("04-block-confirm")
        element("confirm-cancel").tap()

        let deleteFriend = element("chat-info-delete-friend")
        scrollTo(deleteFriend)
        deleteFriend.tap()
        XCTAssertTrue(element("confirm-cancel").waitForExistence(timeout: 4), "删好友确认面板")
        t048Shot("05-delete-friend-confirm")
        element("confirm-cancel").tap()

        let report = element("chat-info-report")
        scrollTo(report)
        report.tap()
        _ = element("report-form").waitForExistence(timeout: 6)
        t048Shot("06-report-page")
        // 夹具没有举报接口，举报页显示“暂不可用”；真实后端为举报表单（`report-form`）。只验证进入举报页，不提交。
        XCTAssertTrue(element("report-form").exists || app.staticTexts["Reportar usuario"].exists, "进入举报页（不提交）")
    }

    /// 2026-12-01 审查 M2：对方已在黑名单里时，私聊信息页按黑名单接口显示“移出黑名单”，解除后变回“拉黑”。
    func testReviewM2ChatInfoShowsServerBlockedStateAndUnblocks() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: [
            "RED_CODE_UI_TESTING_RELATION": "1",
            "RED_CODE_UI_TESTING_PEER_BLOCKED": "alice",
        ])
        openFixtureChat()
        let info = element("chat-actions-more")
        XCTAssertTrue(info.waitForExistence(timeout: 5))
        info.tap()
        XCTAssertTrue(element("chat-info-profile").waitForExistence(timeout: 5))
        let unblock = element("chat-info-unblock")
        scrollTo(unblock)
        XCTAssertTrue(unblock.waitForExistence(timeout: 5), "已拉黑：显示“移出黑名单”")
        XCTAssertFalse(element("chat-info-block").exists)
        reviewShot("m2-01-blocked-state")

        unblock.tap()
        let ok = element("confirm-ok")
        XCTAssertTrue(ok.waitForExistence(timeout: 4), "解除确认面板")
        ok.tap()
        let block = element("chat-info-block")
        XCTAssertTrue(block.waitForExistence(timeout: 5), "解除后变回“拉黑”")
        reviewShot("m2-02-after-unblock")
    }

    /// 2026-12-01 审查 M3：拉黑失败时私聊信息页给出提示（原先失败无任何反馈）。
    func testReviewM3ChatInfoBlockFailureShowsToast() throws {
        launch(with: Self.spanishFixture, environment: [
            "RED_CODE_UI_TESTING_RELATION": "1",
            "RED_CODE_UI_TESTING_BLOCK_FAILS": "1",
        ])
        openFixtureChat()
        let info = element("chat-actions-more")
        XCTAssertTrue(info.waitForExistence(timeout: 5))
        info.tap()
        let block = element("chat-info-block")
        scrollTo(block)
        XCTAssertTrue(block.waitForExistence(timeout: 5))
        block.tap()
        let ok = element("confirm-ok")
        XCTAssertTrue(ok.waitForExistence(timeout: 4), "拉黑确认面板")
        ok.tap()
        // 夹具返回 500 且带英文服务端消息。T051 起 5xx 不显示服务端原文，toast 显示本地化的“服务暂不可用”（es `error_server`）。
        let toast = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "El servicio no está disponible temporalmente")
        ).firstMatch
        let shown = toast.waitForExistence(timeout: 5)
        // toast 只显示约 1.7 秒：出现后立即读同一元素的文案，不在截图之后再查，避免 toast 消失导致假通过。
        let toastLabel = shown ? toast.label : ""
        reviewShot("m3-01-block-failure-toast")
        if !shown {
            let labels = app.staticTexts.allElementsBoundByIndex.prefix(40).map { $0.label }
            let note = XCTAttachment(string: labels.joined(separator: "\n"))
            note.name = "m3-debug-labels"
            note.lifetime = .keepAlways
            add(note)
        }
        XCTAssertTrue(shown, "拉黑失败要有提示")
        XCTAssertFalse(toastLabel.contains("ui-test block failure"), "5xx 不显示服务端原文：\(toastLabel)")
        XCTAssertTrue(element("chat-info-block").exists, "失败后仍显示“拉黑”")
    }

    /// 021 遗留 2：6.9 英寸 iPhone 商店截图（会话列表、聊天、通讯录、设置）。与 iPad 版一样不接触任何凭据：
    /// 先在目标模拟器里手动登录展示账号，再设 `REDCODE_STORE_SHOTS=1`（TEST_RUNNER_ 前缀）运行；未设或未登录则跳过。
    /// 可选 `REDCODE_STORE_LANG`（如 es）；`REDCODE_UITEST_SHOTS` 指定 PNG 输出目录。
    func testStoreScreenshotsIPhone() throws {
        let env = ProcessInfo.processInfo.environment
        guard env["REDCODE_STORE_SHOTS"] == "1" else { throw XCTSkip("未开启商店截图") }
        guard UIDevice.current.userInterfaceIdiom == .phone else { throw XCTSkip("仅 iPhone 运行") }
        app.launchEnvironment["RED_CODE_UI_TESTING"] = nil
        if let lang = env["REDCODE_STORE_LANG"], !lang.isEmpty {
            app.launchArguments = ["-AppleLanguages", "(\(lang))", "-AppleLocale", lang]
        }
        app.launch()
        let chatsTab = element("bottom-tab-chats")
        guard chatsTab.waitForExistence(timeout: 20) else { throw XCTSkip("模拟器未登录测试账号，请先手动登录") }
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        let alert = springboard.alerts.firstMatch
        if alert.waitForExistence(timeout: 3) {
            for label in ["允许", "Allow", "Permitir"] where alert.buttons[label].exists { alert.buttons[label].tap(); break }
        }
        let notNowTitles = ["Ahora no", "Not Now", "以后", "以後", "Plus tard", "Nicht jetzt", "後で", "Не сейчас", "अभी नहीं"]
        for target in [app, springboard] as [XCUIApplication] {
            let notNow = target.buttons.matching(NSPredicate(format: "label IN %@", notNowTitles)).firstMatch
            if notNow.waitForExistence(timeout: 3) { notNow.tap() }
        }
        sleep(4)
        shot("store-69-01-chats")

        let firstRow = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'")).firstMatch
        XCTAssertTrue(firstRow.waitForExistence(timeout: 10), "会话列表有会话")
        firstRow.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 10), "进入聊天")
        sleep(3)
        shot("store-69-02-chat")

        let back = app.buttons["chat-back"]
        XCTAssertTrue(back.waitForExistence(timeout: 5), "聊天页有返回按钮")
        back.tap()
        XCTAssertTrue(chatsTab.waitForExistence(timeout: 5))
        element("bottom-tab-contacts").tap()
        sleep(3)
        shot("store-69-03-contacts")

        element("bottom-tab-settings").tap()
        sleep(3)
        shot("store-69-04-settings")
        element("bottom-tab-chats").tap()
    }

    private func reviewShot(_ name: String) {
        let shot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: shot)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        if let dir = ProcessInfo.processInfo.environment["REVIEW_OUT"], !dir.isEmpty {
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? shot.pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(name).png"))
        }
    }

    /// 011 T038：好友申请按处理日期分组，组标题显示当日通过人数（0 时只显示日期）；同意后今天的人数 +1。
    /// 夹具：`RED_CODE_UI_TESTING_FRIEND_REQUEST_HISTORY=1`（今天通过 1 / 拒绝 1、昨天通过 1、去年通过 1，发出的已通过 1）。
    func testT038FriendRequestDayGroupsAndAcceptedCount() throws {
        launch(
            with: ["--redcode-ui-testing-chat-fixture"],
            environment: ["RED_CODE_UI_TESTING_FRIEND_REQUEST_HISTORY": "1"]
        )
        let tab = element("bottom-tab-contacts")
        XCTAssertTrue(tab.waitForExistence(timeout: 10))
        tab.tap()
        let entry = element("contacts.new-friends")
        XCTAssertTrue(entry.waitForExistence(timeout: 8))
        entry.tap()

        // 与 App 一致按公历 + 本机时区取日期；“昨天”按日历日减一，不用 -86_400 秒（夏令时切换日不准）。
        var gregorian = Calendar(identifier: .gregorian)
        gregorian.timeZone = .current
        func key(_ date: Date) -> String {
            let parts = gregorian.dateComponents([.year, .month, .day], from: date)
            return String(format: "%04d-%02d-%02d", parts.year ?? 0, parts.month ?? 0, parts.day ?? 0)
        }
        let yesterday = gregorian.date(byAdding: .day, value: -1, to: gregorian.startOfDay(for: Date())) ?? Date()
        let todayHeader = element("friend-request-day-\(key(Date()))")
        XCTAssertTrue(todayHeader.waitForExistence(timeout: 8), "今天的日期组")
        // 默认西语：今天“Hoy”，通过 1 人（拒绝的不计）。
        XCTAssertTrue(todayHeader.label.contains("Hoy"), todayHeader.label)
        XCTAssertTrue(todayHeader.label.contains("Aceptados: 1"), todayHeader.label)
        let todayTime = element("friend-request-time-ui-history-today-accepted")
        XCTAssertTrue(todayTime.exists)
        XCTAssertTrue(todayTime.label.hasPrefix("Hoy "), "今天的处理时间带“Hoy”前缀：\(todayTime.label)")
        let yesterdayHeader = element("friend-request-day-\(key(yesterday))")
        XCTAssertTrue(yesterdayHeader.exists, "昨天的日期组")
        XCTAssertTrue(yesterdayHeader.label.contains("Ayer") && yesterdayHeader.label.contains("Aceptados: 1"), yesterdayHeader.label)
        t038Shot("01-incoming-before-accept")

        // V4Pill 的标识不单独暴露，按西语文案“Aceptar”找（只有一条待处理申请）。
        let accept = app.buttons["Aceptar"].firstMatch
        XCTAssertTrue(accept.waitForExistence(timeout: 4), "待处理申请置顶，可同意")
        accept.tap()
        let deadline = Date().addingTimeInterval(8)
        while !todayHeader.label.contains("Aceptados: 2"), Date() < deadline { usleep(200_000) }
        XCTAssertTrue(todayHeader.label.contains("Aceptados: 2"), "同意后今天的通过人数 +1：\(todayHeader.label)")
        XCTAssertTrue(element("friend-request-time-ui-request-incoming").label.hasPrefix("Hoy "), "刚同意的申请显示今天的处理时间")
        t038Shot("02-incoming-after-accept")

        scrollTo(element("friend-request-time-ui-history-old-accepted"))
        let oldTime = element("friend-request-time-ui-history-old-accepted")
        XCTAssertTrue(oldTime.exists)
        XCTAssertNotNil(oldTime.label.range(of: #"^\d{4}-\d{2}-\d{2}$"#, options: .regularExpression), "跨年只显示 yyyy-MM-dd：\(oldTime.label)")
        t038Shot("03-incoming-cross-year")

        app.swipeDown()
        let outgoingTab = app.buttons["Enviadas"].firstMatch
        XCTAssertTrue(outgoingTab.waitForExistence(timeout: 4))
        outgoingTab.tap()
        let outgoingHeader = element("friend-request-day-\(key(Date()))")
        XCTAssertTrue(outgoingHeader.waitForExistence(timeout: 6))
        XCTAssertFalse(outgoingHeader.label.contains("Aceptados"), "发出的申请不计入通过人数，0 时只显示日期：\(outgoingHeader.label)")
        t038Shot("04-outgoing-date-only")
    }

    private func t038Shot(_ name: String) {
        let shot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: shot)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
        if let dir = ProcessInfo.processInfo.environment["T038_OUT"], !dir.isEmpty {
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? shot.pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(name).png"))
        }
    }

    /// 联系人资料页：静音快捷操作（弹静音时长）与媒体分段。
    func testT048ContactProfileMuteAndMedia() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8), "会话列表已加载（资料页按它找私聊会话）")
        let tab = element("bottom-tab-contacts")
        XCTAssertTrue(tab.waitForExistence(timeout: 5))
        tab.tap()
        let row = element("contact-row-alice")
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let mute = element("contact-profile-mute")
        XCTAssertTrue(mute.waitForExistence(timeout: 6), "好友有私聊会话时显示静音")
        let media = element("chat-info-media-tabs")
        XCTAssertTrue(media.waitForExistence(timeout: 6), "媒体分段")
        t048Shot("07-contact-profile")
        mute.tap()
        // 夹具语言为西语（默认）：静音时长面板标题 `v4_mute_for` 与选项 `v4_mute_8h`。
        let sheet = app.staticTexts["Silenciar durante"]
        if !sheet.waitForExistence(timeout: 4) { t048Shot("debug-mute") }
        XCTAssertTrue(sheet.exists, "弹出 v4 静音时长面板")
        XCTAssertTrue(app.staticTexts["8 horas"].exists || app.buttons["8 horas"].exists)
        t048Shot("08-contact-mute-duration")
    }

    /// 附件面板“拍照或录像”：模拟器没有相机，点后提示不可用。
    func testT048AttachCameraEntry() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        openFixtureChat()
        let more = element("composer-more")
        XCTAssertTrue(more.waitForExistence(timeout: 5))
        more.tap()
        // 面板容器的标识会覆盖子项标识，按西语文案 `v4_attach_camera` 找按钮。
        let camera = app.buttons["Hacer foto o vídeo"]
        if !camera.waitForExistence(timeout: 4) { t048Shot("debug-attach") }
        XCTAssertTrue(camera.exists)
        t048Shot("09-attach-camera-row")
        camera.tap()
        XCTAssertTrue(app.staticTexts["Este dispositivo no tiene cámara disponible"].waitForExistence(timeout: 4))
        t048Shot("10-camera-unavailable-toast")
    }

    /// 外部打开 `redcode-im://group/<群 ID>`：切到聊天 Tab 并推入加群页。
    func testT048GroupDeepLinkOpensJoinPage() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8))
        element("bottom-tab-contacts").tap()
        let url = try XCTUnwrap(URL(string: "redcode-im://group/0f8fad5b-d9cb-469f-a165-70867728950e"))
        XCUIDevice.shared.system.open(url)
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for name in ["Open", "打开", "Abrir"] {
            let button = springboard.buttons[name]
            if button.waitForExistence(timeout: 2) { button.tap(); break }
        }
        XCTAssertTrue(app.wait(for: .runningForeground, timeout: 8))
        if !element("group-join-lookup").waitForExistence(timeout: 10) { t048Shot("debug-deeplink") }
        XCTAssertTrue(element("group-join-lookup").exists, "加群页")
        t048Shot("11-deeplink-join-page")
    }

    // MARK: 011 T046 / T047（夹具：RED_CODE_UI_TESTING_*，见 App/UITestingDependencies.swift）

    /// 截图：XCTest 附件 + `REDCODE_UITEST_SHOTS` 目录（xcodebuild 用 TEST_RUNNER_ 前缀传入）。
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

    private func dumpTree(_ name: String) {
        guard let dir = ProcessInfo.processInfo.environment["REDCODE_UITEST_SHOTS"], !dir.isEmpty else { return }
        try? app.debugDescription.write(toFile: "\(dir)/\(name).txt", atomically: true, encoding: .utf8)
    }

    func testConnectingStatusAppearsAfterGraceInChatListAndChat() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: ["RED_CODE_UI_TESTING_WS_STATUS": "connecting"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 5))
        let status = element("chats-connection-status")
        XCTAssertFalse(status.exists, "未鉴权 3 秒内不提示连接中")
        XCTAssertTrue(status.waitForExistence(timeout: 6), "未鉴权持续 3 秒后标题显示连接中")
        shot("t046-chatlist-connecting")

        app.buttons["chat.row.ui-room"].tap()
        XCTAssertTrue(element("chat-connection-status").waitForExistence(timeout: 5), "会话页副标题显示连接中")
        shot("t046-chat-connecting")
    }

    func testConnectedShowsNoStatus() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 5))
        sleep(4)
        XCTAssertFalse(element("chats-connection-status").exists, "已鉴权不显示连接状态")
    }

    func testBackToLatestAppearsWhenScrolledUpAndCountsNewMessages() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: [
            "RED_CODE_UI_TESTING_HISTORY": "40",
            "RED_CODE_UI_TESTING_INCOMING": "25,3",
        ])
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        row.tap()
        let fixtureMessage = element("chat.message.ui-message-2")
        let opened = fixtureMessage.waitForExistence(timeout: 8)
        dumpTree("t046-chat-open")
        XCTAssertTrue(opened)
        let button = element("chat.back-to-latest")
        XCTAssertFalse(button.exists, "在底部时不显示回到底部")

        let list = app.collectionViews.firstMatch.exists ? app.collectionViews.firstMatch : app.tables.firstMatch
        for _ in 0..<3 { list.swipeDown(velocity: .fast) }
        XCTAssertTrue(button.waitForExistence(timeout: 3), "上翻离开底部后出现回到底部")
        shot("t046-scrolled-up")

        XCTAssertTrue(element("chat.back-to-latest.badge").waitForExistence(timeout: 30), "离开底部时收到新消息显示计数")
        let deadline = Date().addingTimeInterval(5)
        while Date() < deadline, !(button.value as? String ?? "").hasPrefix("3 ") { usleep(200_000) }
        XCTAssertTrue((button.value as? String ?? "").hasPrefix("3 "), "计数为 3，实际 \(button.value ?? "nil")")
        XCTAssertFalse(element("chat.message.ui-incoming-2").isHittable, "新消息不打断阅读（不自动滚到底部）")
        shot("t046-new-messages-badge")

        button.tap()
        sleep(1)
        shot("t046-after-tap")
        XCTAssertTrue(element("chat.message.ui-incoming-2").waitForExistence(timeout: 3))
        let hideDeadline = Date().addingTimeInterval(3)
        while Date() < hideDeadline, button.exists { usleep(200_000) }
        XCTAssertFalse(button.exists, "回到最新后按钮收起")
        XCTAssertTrue(element("chat.message.ui-incoming-2").isHittable, "点按钮回到最新")
        shot("t046-back-to-latest")
    }

    func testGlobalSearchSegmentsSearchAsYouTypeAndOpenResults() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 5))
        element("chat-search").tap()
        XCTAssertTrue(element("global-search-blank").waitForExistence(timeout: 5), "空关键词显示提示空态")
        shot("t047-blank")

        let input = app.textFields["global-search-input"]
        input.tap()
        input.typeText("Ali")
        // 不按回车：停顿 300ms 后自动搜索（聊天 / 联系人本地即时出现）。
        let chatHit = element("global-search-chat-ui-room").waitForExistence(timeout: 5)
        dumpTree("t047-typed")
        shot("t047-typed")
        XCTAssertTrue(chatHit, "聊天段命中会话")
        XCTAssertTrue(element("global-search-segments").exists)
        shot("t047-chats")

        element("v4-segment-people").tap()
        XCTAssertTrue(element("global-search-person-alice").waitForExistence(timeout: 3), "联系人段命中好友")
        element("v4-segment-usernames").tap()
        XCTAssertTrue(element("global-search-person-alice").waitForExistence(timeout: 5), "@用户名段为 /users/search 结果")
        shot("t047-usernames")

        element("global-search-person-alice").tap()
        XCTAssertTrue(app.buttons["chat-back"].waitForExistence(timeout: 5), "点好友进入私聊")
        app.buttons["chat-back"].tap()

        XCTAssertTrue(input.waitForExistence(timeout: 5))
        input.tap()
        input.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: 3) + "bob")
        element("v4-segment-usernames").tap()
        XCTAssertTrue(element("global-search-person-bob-ui").waitForExistence(timeout: 5), "非好友用户名结果")
        shot("t047-bob")
        element("global-search-person-bob-ui").tap()
        XCTAssertFalse(app.buttons["chat-back"].waitForExistence(timeout: 2), "非好友不直接进私聊")
        shot("t047-profile")

        app.terminate()
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        element("chat-search").tap()
        app.textFields["global-search-input"].tap()
        app.textFields["global-search-input"].typeText("zzzz")
        let empty = element("global-search-empty").waitForExistence(timeout: 5)
        if !empty, element("global-search-error").exists {
            dumpTree("t047-error")
        }
        shot("t047-no-results")
        dumpTree("t047-no-results")
        XCTAssertTrue(empty, "全部为空时显示没有找到结果")
        shot("t047-no-results")
    }

    // MARK: 011 T045 真实账号（生产环境 2）：打开中的群会话随角色变化实时刷新

    /// 需要 REDCODE_T045_DIR（与主机协调脚本交换步骤文件）、REDCODE_T045_ROOM、REDCODE_ACC_USER / REDCODE_ACC_PASS
    /// （xcodebuild 用 TEST_RUNNER_ 前缀传入），缺失则跳过。协调脚本以群主身份经 API 任命 / 撤销本账号为管理员。
    func testT045LiveGroupRoleRefreshWithRealAccount() throws {
        let env = ProcessInfo.processInfo.environment
        guard let dir = env["REDCODE_T045_DIR"], let room = env["REDCODE_T045_ROOM"],
              let user = env["REDCODE_ACC_USER"], let pass = env["REDCODE_ACC_PASS"] else {
            throw XCTSkip("缺少 T045 真实账号参数")
        }
        func mark(_ name: String) { FileManager.default.createFile(atPath: "\(dir)/\(name)", contents: Data()) }
        func waitFile(_ name: String, timeout: TimeInterval) -> Bool {
            let deadline = Date().addingTimeInterval(timeout)
            while Date() < deadline {
                if FileManager.default.fileExists(atPath: "\(dir)/\(name)") { return true }
                usleep(300_000)
            }
            return false
        }
        app.launchEnvironment["RED_CODE_UI_TESTING"] = nil
        app.launch()
        let submit = app.buttons["auth.submit"]
        XCTAssertTrue(submit.waitForExistence(timeout: 20), "需要从登录页开始（模拟器上不能有已登录会话）")
        let account = app.textFields["auth.account.input"]
        account.tap()
        account.typeText(user)
        let password = app.secureTextFields["auth.password.input"]
        password.tap()
        password.typeText(pass)
        if element("auth.heading").exists { element("auth.heading").tap() }
        let checkbox = element("auth.terms.checkbox")
        if checkbox.waitForExistence(timeout: 5), !checkbox.isSelected { checkbox.tap() }
        if submit.isHittable { submit.tap() } else { app.keyboards.buttons["Go"].tap() }
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for name in ["Allow", "允许", "Permitir"] where springboard.alerts.buttons[name].waitForExistence(timeout: 4) {
            springboard.alerts.buttons[name].tap()
            break
        }
        if element("auth.terms-prompt.confirm").waitForExistence(timeout: 2) { element("auth.terms-prompt.confirm").tap() }

        let row = app.buttons["chat.row.\(room)"]
        XCTAssertTrue(row.waitForExistence(timeout: 40), "列表里出现临时群")
        sleep(2)
        row.tap()
        // 刚登录时列表还在刷新，第一次点按可能落空：没进会话就再点一次（与夹具用例同一做法）。
        if !app.buttons["chat-back"].waitForExistence(timeout: 6) { app.buttons["chat.row.\(room)"].tap() }
        XCTAssertTrue(app.buttons["chat-back"].waitForExistence(timeout: 10))
        sleep(3)
        let members = element("chat-header-members")
        XCTAssertFalse(members.exists, "普通成员不显示成员数")
        shot("t045-1-member")
        mark("ready")

        XCTAssertTrue(waitFile("admin", timeout: 90), "协调脚本任命管理员")
        XCTAssertTrue(members.waitForExistence(timeout: 15), "被任命为管理员后会话页头部实时显示成员数（权限重读）")
        shot("t045-2-admin")
        mark("ack-admin")

        XCTAssertTrue(waitFile("revoked", timeout: 90), "协调脚本撤销管理员")
        let deadline = Date().addingTimeInterval(15)
        while Date() < deadline, members.exists { usleep(300_000) }
        XCTAssertFalse(members.exists, "撤销管理员后成员数实时消失")
        shot("t045-3-revoked")
        mark("ack-revoked")

        XCTAssertTrue(waitFile("owner", timeout: 90), "协调脚本把群主转给本账号")
        XCTAssertTrue(members.waitForExistence(timeout: 15), "成为群主后会话页实时显示成员数")
        shot("t045-4-owner")
        mark("done")
    }

    // MARK: 011 T052（夹具，西语界面，不连真实后端）

    private func t052Shot(_ name: String) { shot("t052-\(name)") }

    private func openFixtureRoom() {
        let row = app.buttons["chat.row.ui-room"]
        XCTAssertTrue(row.waitForExistence(timeout: 10))
        row.tap()
        if !app.buttons["chat-back"].waitForExistence(timeout: 5), row.exists { row.tap() }
        XCTAssertTrue(app.buttons["chat-back"].waitForExistence(timeout: 5), "进入会话页")
    }

    private func composerValue() -> String {
        "\(element("chat.composer.input").value ?? "")"
    }

    /// 撤回自己的消息：胶囊“Retiraste un mensaje”+“Volver a editar”，点按把原文放回输入框；撤回占位长按只有“删除”。
    func testT052RecallNoticeReeditAndDeleteForMe() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        openFixtureRoom()
        let own = element("chat.message.ui-message-2")
        XCTAssertTrue(own.waitForExistence(timeout: 5))
        own.press(forDuration: 0.8)
        let recall = element("message-action-recall")
        XCTAssertTrue(recall.waitForExistence(timeout: 5), "自己的消息菜单有撤回")
        recall.tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons["Retirar este mensaje"].tap()

        let reedit = element("message-recall-reedit-ui-message-2")
        if !reedit.waitForExistence(timeout: 6) { dumpTree("t052-recall") }
        XCTAssertTrue(reedit.exists, "本人撤回后显示重新编辑")
        XCTAssertTrue(
            app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "Retiraste un mensaje")).firstMatch.exists,
            "撤回提示为“你撤回了一条消息”（西语）"
        )
        t052Shot("1-recalled")
        reedit.tap()
        XCTAssertEqual(composerValue(), "这是本机 Simulator 聊天夹具", "原文放回输入框")
        XCTAssertFalse(reedit.waitForExistence(timeout: 1), "取用后不再显示重新编辑")
        t052Shot("2-reedit")

        // 撤回占位长按：只有“删除（仅自己）”。
        // 行标识 chat.message.<id> 覆盖胶囊自身标识：按撤回文案找。
        let pill = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "Retiraste un mensaje")).firstMatch
        XCTAssertTrue(pill.waitForExistence(timeout: 3))
        pill.press(forDuration: 0.8)
        let delete = element("message-action-delete")
        XCTAssertTrue(delete.waitForExistence(timeout: 5), "撤回占位可长按删除")
        XCTAssertFalse(element("message-action-reply").exists)
        XCTAssertFalse(element("message-action-copy").exists)
        t052Shot("3-recalled-menu")
        delete.tap()
        XCTAssertTrue(element("chat-delete-confirm").waitForExistence(timeout: 5), "删除确认面板")
        XCTAssertFalse(element("confirm-checkbox").exists, "撤回占位没有“同时为对方删除”")
    }

    /// 草稿：输入后返回列表，行显示“[Borrador]”；再进会话恢复；发送后草稿消失。
    func testT052DraftPersistsAcrossNavigation() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        openFixtureRoom()
        let input = element("chat.composer.input")
        XCTAssertTrue(input.waitForExistence(timeout: 5))
        input.tap()
        input.typeText("borrador t052")
        app.buttons["chat-back"].tap()
        let draftRow = element("chat.row.draft")
        XCTAssertTrue(draftRow.waitForExistence(timeout: 5), "列表行显示草稿")
        XCTAssertTrue(
            app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "[Borrador]")).firstMatch.exists
        )
        t052Shot("4-draft-row")
        openFixtureRoom()
        XCTAssertEqual(composerValue(), "borrador t052", "再进会话恢复草稿")
        element("chat.composer.send").tap()
        app.buttons["chat-back"].tap()
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 5))
        sleep(1)
        XCTAssertFalse(element("chat.row.draft").exists, "发送后草稿清除")
    }

    /// 空会话：玻璃卡片 + 问候大表情，点按发出 👋 后卡片消失。
    func testT052EmptyChatCardSendsGreeting() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: ["RED_CODE_UI_TESTING_EMPTY_ROOM": "1"])
        openFixtureRoom()
        let card = element("chat-empty-card")
        XCTAssertTrue(card.waitForExistence(timeout: 5), "空会话卡片")
        t052Shot("5-empty-card")
        element("chat-empty-greet").tap()
        let greeting = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'chat.message.'")).firstMatch
        XCTAssertTrue(greeting.waitForExistence(timeout: 5), "发出问候消息")
        XCTAssertFalse(card.exists, "有消息后卡片消失")
        t052Shot("6-greeting-sent")
    }

    /// 媒体预览“更多”：v4 玻璃底部菜单（保存 / 复制图片 / 定位 / 删除）；复制图片提示；删除进入删除确认。
    func testT052MediaPreviewMoreMenu() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: ["RED_CODE_UI_TESTING_IMAGE": "1"])
        openFixtureRoom()
        let image = element("chat.message.ui-image-1")
        XCTAssertTrue(image.waitForExistence(timeout: 5))
        sleep(1)
        image.tap()
        let more = element("media.preview.more")
        if !more.waitForExistence(timeout: 6) { dumpTree("t052-media-open"); t052Shot("debug-media-open") }
        XCTAssertTrue(more.exists, "打开媒体预览")
        sleep(1)
        more.tap()
        let copy = app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", "Copiar imagen")).firstMatch
        if !copy.waitForExistence(timeout: 5) { dumpTree("t052-media-more") }
        XCTAssertTrue(copy.exists, "v4 菜单含复制图片")
        XCTAssertTrue(app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", "Eliminar")).firstMatch.exists)
        XCTAssertEqual(app.sheets.count, 0, "不是系统 confirmationDialog")
        t052Shot("7-media-more")
        copy.tap()
        XCTAssertTrue(
            app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "Imagen copiada")).firstMatch.waitForExistence(timeout: 4),
            "复制成功提示"
        )
        t052Shot("8-image-copied")
        more.tap()
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", "Eliminar")).firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 4))
        delete.tap()
        XCTAssertTrue(element("chat-delete-confirm").waitForExistence(timeout: 6), "关闭预览后弹删除确认")
        t052Shot("9-media-delete-confirm")
    }

    /// 回归：长按图片消息必须弹出操作菜单（含“引用”），且松手后不能误打开媒体预览。
    func testImageLongPressOpensReplyMenu() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"], environment: ["RED_CODE_UI_TESTING_IMAGE": "1"])
        openFixtureRoom()
        let image = element("chat.message.ui-image-1")
        XCTAssertTrue(image.waitForExistence(timeout: 5))
        sleep(1)
        image.press(forDuration: 0.8)
        let reply = element("message-action-reply")
        XCTAssertTrue(reply.waitForExistence(timeout: 5), "长按图片应弹出含引用按钮的操作菜单")
        XCTAssertFalse(element("media.preview.more").exists, "长按图片松手后不应误打开全屏预览")
        reply.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 4), "点击引用后仍停留在聊天页")
    }

    /// 联系人资料“删除好友”确认用 v4 玻璃面板（不再是系统 alert）。
    func testT052ContactProfileConfirmUsesV4Panel() throws {
        launch(with: ["--redcode-ui-testing-chat-fixture"])
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 8))
        element("bottom-tab-contacts").tap()
        let row = element("contact-row-alice")
        XCTAssertTrue(row.waitForExistence(timeout: 8))
        row.tap()
        let moreButton = element("contact-profile-more")
        if !moreButton.waitForExistence(timeout: 6) { dumpTree("t052-profile") }
        moreButton.tap()
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", "Eliminar amigo")).firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 4))
        delete.tap()
        XCTAssertTrue(element("contact-profile-delete-friend-confirm").waitForExistence(timeout: 5), "v4 确认面板")
        XCTAssertEqual(app.alerts.count, 0, "不是系统 alert")
        t052Shot("10-contact-delete-confirm")
        element("confirm-cancel").tap()
        XCTAssertFalse(element("contact-profile-delete-friend-confirm").waitForExistence(timeout: 2))
    }

    // MARK: 2026-12-01 iOS T052～T054 审查修复（夹具，西语）

    private func rfShot(_ name: String) { shot("rf-\(name)") }

    /// 夹具 + 西语界面（与模拟器系统语言无关，文案断言按西语）。
    /// 正常版的界面语言 = 已保存的选择（`redcode.app_language`），没有选择才跟随系统（`AppLanguage.systemPreferredLanguages`
    /// 读全局域，不保证读到启动参数里的 `-AppleLanguages`）。这里再用参数域的 `-redcode.app_language es` 显式锁定，
    /// 不写入持久化设置，避免依赖模拟器系统语言或 app 域残留。
    private static let spanishFixture = [
        "--redcode-ui-testing-chat-fixture", "-redcode.app_language", "es",
        "-AppleLanguages", "(es)", "-AppleLocale", "es_ES",
    ]

    /// 审查发现 3：输入框已有文字时“重新编辑”追加原文，不覆盖。
    func testReviewFixReeditAppendsToExistingComposerText() throws {
        launch(with: Self.spanishFixture)
        openFixtureRoom()
        let own = element("chat.message.ui-message-2")
        XCTAssertTrue(own.waitForExistence(timeout: 5))
        own.press(forDuration: 0.8)
        let recall = element("message-action-recall")
        XCTAssertTrue(recall.waitForExistence(timeout: 5))
        recall.tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons["Retirar este mensaje"].tap()
        let reedit = element("message-recall-reedit-ui-message-2")
        XCTAssertTrue(reedit.waitForExistence(timeout: 6))
        let input = element("chat.composer.input")
        input.tap()
        input.typeText("nuevo")
        reedit.tap()
        let value = composerValue()
        rfShot("3-reedit-appended")
        XCTAssertTrue(value.hasPrefix("nuevo"), "保留已输入的文字：\(value)")
        XCTAssertTrue(value.contains("这是本机 Simulator 聊天夹具"), "追加撤回原文：\(value)")
    }

    /// 审查发现 4：被动退出（刷新被拒 401）同样清草稿；重新登录后列表与输入框都没有旧草稿。
    func testReviewFixPassiveLogoutClearsDrafts() throws {
        launch(
            with: Self.spanishFixture,
            environment: ["RED_CODE_UI_TESTING_REFRESH_STATUS": "401", "RED_CODE_UI_TESTING_SESSION_END_AFTER": "16"]
        )
        openFixtureRoom()
        let input = element("chat.composer.input")
        XCTAssertTrue(input.waitForExistence(timeout: 5))
        input.tap()
        input.typeText("borrador pasivo")
        app.buttons["chat-back"].tap()
        XCTAssertTrue(element("chat.row.draft").waitForExistence(timeout: 5), "被动退出前列表行显示草稿")
        rfShot("4-draft-before-passive-logout")
        let submit = app.buttons["auth.submit"]
        XCTAssertTrue(submit.waitForExistence(timeout: 30), "被动退出回到登录页")
        fillLoginForm()
        submit.tap()
        let agree = element("auth.terms-prompt.agree")
        if agree.waitForExistence(timeout: 3) { agree.tap() }
        XCTAssertTrue(app.buttons["chat.row.ui-room"].waitForExistence(timeout: 15), "重新登录")
        sleep(1)
        rfShot("4-after-relogin")
        XCTAssertFalse(element("chat.row.draft").exists, "被动退出已清除草稿")
        openFixtureRoom()
        XCTAssertFalse(composerValue().contains("borrador pasivo"), "输入框没有旧草稿")
    }

    /// 审查发现 7：相册消息从预览删除时，确认面板注明整组张数。
    func testReviewFixAlbumDeleteConfirmMentionsWholeAlbum() throws {
        launch(
            with: Self.spanishFixture,
            environment: ["RED_CODE_UI_TESTING_IMAGE": "1", "RED_CODE_UI_TESTING_ALBUM": "1"]
        )
        openFixtureRoom()
        let album = element("chat.message.ui-image-1")
        XCTAssertTrue(album.waitForExistence(timeout: 5))
        sleep(1)
        album.tap()
        let more = element("media.preview.more")
        XCTAssertTrue(more.waitForExistence(timeout: 6), "打开预览")
        more.tap()
        let delete = app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", "Eliminar")).firstMatch
        XCTAssertTrue(delete.waitForExistence(timeout: 4))
        delete.tap()
        XCTAssertTrue(element("chat-delete-confirm").waitForExistence(timeout: 6), "删除确认面板")
        let note = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "álbum de 3")).firstMatch
        let shown = note.waitForExistence(timeout: 3)
        rfShot("7-album-delete-confirm")
        if !shown { dumpTree("rf-album-confirm") }
        XCTAssertTrue(shown, "注明将删除整组 3 张")
    }

    /// 审查发现 9：问候表情快速连点只发出一条 👋。
    func testReviewFixGreetingDoubleTapSendsOnce() throws {
        launch(with: Self.spanishFixture, environment: ["RED_CODE_UI_TESTING_EMPTY_ROOM": "1"])
        openFixtureRoom()
        let greet = element("chat-empty-greet")
        XCTAssertTrue(greet.waitForExistence(timeout: 5))
        greet.doubleTap()
        sleep(2)
        let sent = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'chat.message.'"))
        // 同一条消息的行与气泡可能共用标识：按标识去重计条数。
        let ids = Set(sent.allElementsBoundByIndex.map { $0.identifier })
        rfShot("9-greeting-double-tap")
        XCTAssertEqual(ids.count, 1, "连点只发一条问候：\(ids)")
    }

    /// 审查发现 11：退出登录等待撤销期间，退出行显示进度且不可再点。
    func testReviewFixLogoutShowsProgressWhileRevoking() throws {
        launch(with: Self.spanishFixture, environment: ["RED_CODE_UI_TESTING_REVOKE_DELAY": "4"])
        let settingsTab = element("bottom-tab-settings")
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 10))
        settingsTab.tap()
        let logout = element("logout")
        XCTAssertTrue(logout.waitForExistence(timeout: 5))
        for _ in 0..<6 where !logout.isHittable { app.swipeUp() }
        logout.tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons.element(boundBy: alert.buttons.count - 1).tap()
        let progress = element("logout-progress")
        XCTAssertTrue(progress.waitForExistence(timeout: 2), "退出中显示进度")
        XCTAssertFalse(element("logout").exists, "退出中不能再点“退出登录”")
        rfShot("11-logout-progress")
        XCTAssertTrue(app.buttons["auth.submit"].waitForExistence(timeout: 15), "撤销结束后回到登录页")
    }

    // MARK: 审查修复真实账号（生产环境 2）：访问令牌过期时退出仍撤销 + 已归档群静音时长

    /// 需要 REDCODE_RF_DIR（与主机脚本交换步骤文件）、REDCODE_RF_GROUP_ID、REDCODE_ACC_USER / REDCODE_ACC_PASS
    /// （TEST_RUNNER_ 前缀传入），缺失则跳过。步骤：登录 → ready；主机记录初始状态写 go → 在 App 里归档测试群 →
    /// 已归档 → 群 → 群资料 → 静音 1 小时 → muted；主机核对服务端已静音写 go2 → 取消静音 → unmuted；
    /// 主机核对写 go3 → 重启 App → 从已归档取消归档（还原）→ 退出登录（撤销前令牌被钩子置为无效）→ done。
    func testReviewFixRealAccountExpiredTokenLogoutAndArchivedGroupMute() throws {
        let env = ProcessInfo.processInfo.environment
        guard let dir = env["REDCODE_RF_DIR"], let groupID = env["REDCODE_RF_GROUP_ID"],
              let user = env["REDCODE_ACC_USER"], let pass = env["REDCODE_ACC_PASS"] else {
            throw XCTSkip("缺少审查修复真实账号参数")
        }
        func mark(_ name: String) { FileManager.default.createFile(atPath: "\(dir)/\(name)", contents: Data()) }
        func waitFile(_ name: String, timeout: TimeInterval) -> Bool {
            let deadline = Date().addingTimeInterval(timeout)
            while Date() < deadline {
                if FileManager.default.fileExists(atPath: "\(dir)/\(name)") { return true }
                usleep(300_000)
            }
            return false
        }
        app.launchEnvironment["RED_CODE_UI_TESTING"] = nil
        app.launchEnvironment["RED_CODE_DEBUG_EXPIRE_ACCESS_TOKEN_BEFORE_REVOKE"] = "1"
        app.launch()
        let submit = app.buttons["auth.submit"]
        let settingsTab = element("bottom-tab-settings")
        if !settingsTab.waitForExistence(timeout: 8) {
            XCTAssertTrue(submit.waitForExistence(timeout: 20), "需要从登录页开始")
            let account = app.textFields["auth.account.input"]
            account.tap()
            account.typeText(user)
            let password = app.secureTextFields["auth.password.input"]
            password.tap()
            password.typeText(pass)
            if element("auth.heading").exists { element("auth.heading").tap() }
            let checkbox = element("auth.terms.checkbox")
            if checkbox.waitForExistence(timeout: 5), !checkbox.isSelected { checkbox.tap() }
            if submit.isHittable { submit.tap() } else { app.keyboards.buttons["Go"].tap() }
            if element("auth.terms-prompt.agree").waitForExistence(timeout: 3) { element("auth.terms-prompt.agree").tap() }
            let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            for name in ["Allow", "允许", "Permitir"] where springboard.alerts.buttons[name].waitForExistence(timeout: 4) {
                springboard.alerts.buttons[name].tap()
                break
            }
        }
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 40), "登录后进入主界面")
        sleep(3)
        rfShot("real-1-signed-in")
        mark("ready")
        XCTAssertTrue(waitFile("go", timeout: 120), "主机脚本已记录初始状态")
        let archiveTitles = ["Archivar", "Archive", "归档", "歸檔", "Archiver", "Archivieren", "アーカイブ", "Архивировать", "संग्रहित करें"]
        let unarchiveTitles = ["Desarchivar", "Unarchive", "取消归档", "取消歸檔", "Désarchiver", "Dearchivieren", "アーカイブ解除", "Вернуть из архива", "संग्रह से निकालें"]
        func tapSheetAction(_ titles: [String], _ debugName: String) {
            let action = app.descendants(matching: .any).matching(NSPredicate(format: "label IN %@", titles)).firstMatch
            if !action.waitForExistence(timeout: 5) { dumpTree(debugName) }
            XCTAssertTrue(action.exists, debugName)
            action.tap()
        }

        // 发现 2：在 App 里归档测试群 → 从“已归档”打开群 → 群资料 → 静音 1 小时（群不在会话列表）。
        element("bottom-tab-chats").tap()
        let chatRow = element("chat.row.\(groupID)")
        XCTAssertTrue(chatRow.waitForExistence(timeout: 20), "会话列表有测试群")
        chatRow.press(forDuration: 1.0)
        tapSheetAction(archiveTitles, "rf-archive-action")
        sleep(2)
        mark("archived")
        let archiveEntry = element("chat-archive-entry")
        XCTAssertTrue(archiveEntry.waitForExistence(timeout: 20), "会话列表有“已归档”入口")
        archiveEntry.tap()
        let row = element("archive.row.\(groupID)")
        if !row.waitForExistence(timeout: 15) { dumpTree("rf-archive-list") }
        XCTAssertTrue(row.exists, "已归档里有测试群")
        row.tap()
        let title = element("chat-header-title")
        XCTAssertTrue(title.waitForExistence(timeout: 10), "进入群聊")
        title.tap()
        let quickMute = element("v4-group-quick-mute")
        XCTAssertTrue(quickMute.waitForExistence(timeout: 10), "群资料快捷静音")
        quickMute.tap()
        let oneHourTitles = ["1 hora", "1 hour", "1 小时", "1 小時", "1 heure", "1 Stunde", "1時間", "1 час", "1 घंटा"]
        let oneHour = app.descendants(matching: .any)
            .matching(NSPredicate(format: "label IN %@", oneHourTitles)).firstMatch
        if !oneHour.waitForExistence(timeout: 5) { dumpTree("rf-mute-sheet") }
        XCTAssertTrue(oneHour.exists, "静音时长面板")
        rfShot("real-2-mute-duration")
        oneHour.tap()
        sleep(3)
        rfShot("real-3-muted")
        mark("muted")
        XCTAssertTrue(waitFile("go2", timeout: 60), "主机核对服务端已静音")
        quickMute.tap()
        sleep(3)
        rfShot("real-4-unmuted")
        mark("unmuted")
        XCTAssertTrue(waitFile("go3", timeout: 60), "主机核对服务端已取消静音")

        // 还原：重启 App 后从“已归档”取消归档测试群。
        app.terminate()
        app.launch()
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 30), "重启后仍登录")
        element("bottom-tab-chats").tap()
        XCTAssertTrue(archiveEntry.waitForExistence(timeout: 20))
        archiveEntry.tap()
        XCTAssertTrue(row.waitForExistence(timeout: 15))
        row.press(forDuration: 1.0)
        tapSheetAction(unarchiveTitles, "rf-unarchive-action")
        sleep(2)
        mark("unarchived")
        if app.buttons["archive-back"].exists { app.buttons["archive-back"].tap() }

        // 发现 1：退出登录；钩子在撤销前让访问令牌失效。
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 10))
        settingsTab.tap()
        let logout = element("logout")
        XCTAssertTrue(logout.waitForExistence(timeout: 10))
        for _ in 0..<6 where !logout.isHittable { app.swipeUp() }
        logout.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.25)).tap()
        let alert = app.alerts.firstMatch
        XCTAssertTrue(alert.waitForExistence(timeout: 5), "退出确认")
        alert.buttons.element(boundBy: alert.buttons.count - 1).tap()
        XCTAssertTrue(submit.waitForExistence(timeout: 20), "退出后回到登录页")
        sleep(1)
        XCTAssertFalse(element("auth.error").exists, "手动退出不显示被动退出原因")
        rfShot("real-5-logged-out")
        mark("done")
    }

    // MARK: 011 T054 真实账号（生产环境 2）：手动退出登录撤销本机服务端会话

    /// 需要 REDCODE_T054_DIR（与主机脚本交换步骤文件）、REDCODE_ACC_USER / REDCODE_ACC_PASS（TEST_RUNNER_ 前缀传入），
    /// 缺失则跳过。主机脚本在 ready 后经 API 确认本机会话有效，写 go；本用例退出登录后写 done，主机再核对已撤销。
    func testT054ManualLogoutRevokesServerSessionWithRealAccount() throws {
        let env = ProcessInfo.processInfo.environment
        guard let dir = env["REDCODE_T054_DIR"], let user = env["REDCODE_ACC_USER"], let pass = env["REDCODE_ACC_PASS"] else {
            throw XCTSkip("缺少 T054 真实账号参数")
        }
        func mark(_ name: String) { FileManager.default.createFile(atPath: "\(dir)/\(name)", contents: Data()) }
        func waitFile(_ name: String, timeout: TimeInterval) -> Bool {
            let deadline = Date().addingTimeInterval(timeout)
            while Date() < deadline {
                if FileManager.default.fileExists(atPath: "\(dir)/\(name)") { return true }
                usleep(300_000)
            }
            return false
        }
        app.launchEnvironment["RED_CODE_UI_TESTING"] = nil
        app.launch()
        let submit = app.buttons["auth.submit"]
        let settingsTab = element("bottom-tab-settings")
        // 上一轮中断时本机会话可能仍有效：已在主界面则直接进入退出步骤（主机脚本按设备号核对）。
        if !settingsTab.waitForExistence(timeout: 8) {
            XCTAssertTrue(submit.waitForExistence(timeout: 20), "需要从登录页开始")
            let account = app.textFields["auth.account.input"]
            account.tap()
            account.typeText(user)
            let password = app.secureTextFields["auth.password.input"]
            password.tap()
            password.typeText(pass)
            if element("auth.heading").exists { element("auth.heading").tap() }
            let checkbox = element("auth.terms.checkbox")
            if checkbox.waitForExistence(timeout: 5), !checkbox.isSelected { checkbox.tap() }
            if submit.isHittable { submit.tap() } else { app.keyboards.buttons["Go"].tap() }
            if element("auth.terms-prompt.agree").waitForExistence(timeout: 3) { element("auth.terms-prompt.agree").tap() }
            let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            for name in ["Allow", "允许", "Permitir"] where springboard.alerts.buttons[name].waitForExistence(timeout: 4) {
                springboard.alerts.buttons[name].tap()
                break
            }
        }
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 40), "登录后进入主界面")
        sleep(3)
        shot("t054-1-signed-in")
        mark("ready")
        XCTAssertTrue(waitFile("go", timeout: 120), "主机脚本确认本机会话有效")

        settingsTab.tap()
        let logout = element("logout")
        XCTAssertTrue(logout.waitForExistence(timeout: 10))
        for _ in 0..<6 where !logout.isHittable { app.swipeUp() }
        // 小屏上悬浮底栏可能盖住按钮下沿：点按钮上部。
        logout.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.25)).tap()
        let alert = app.alerts.firstMatch
        if !alert.waitForExistence(timeout: 5) { dumpTree("t054-logout") }
        XCTAssertTrue(alert.exists, "退出确认")
        alert.buttons.element(boundBy: alert.buttons.count - 1).tap()
        XCTAssertTrue(submit.waitForExistence(timeout: 20), "退出后回到登录页")
        sleep(1)
        XCTAssertFalse(element("auth.error").exists, "手动退出不显示被动退出原因")
        shot("t054-2-logged-out")
        mark("done")
    }

    private func fillLoginForm() {
        let accountInput = app.textFields["auth.account.input"]
        XCTAssertTrue(accountInput.waitForExistence(timeout: 5))
        accountInput.tap()
        accountInput.typeText("uitest")

        let passwordInput = app.secureTextFields["auth.password.input"]
        XCTAssertTrue(passwordInput.waitForExistence(timeout: 5))
        passwordInput.tap()
        passwordInput.typeText("password123")
        // v4 登录页无导航栏：点标题收起键盘，避免键盘遮住“登录”按钮。
        let heading = element("auth.heading")
        if heading.exists { heading.tap() }
    }

    private func launch(with arguments: [String], environment: [String: String] = [:]) {
        app.launchArguments = arguments
        environment.forEach { key, value in
            app.launchEnvironment[key] = value
        }
        app.launch()
    }
}

// MARK: - 023 兑换码：设置 → 我的订阅（夹具 `UITestingRedeemFixture`，不连任何服务端）

extension RedCodeIMUITests {
    /// 简体中文界面（参数域锁定，不写持久化设置）。
    private static let chineseRedeemFixture = [
        "--redcode-ui-testing-chat-fixture", "-redcode.app_language", "zh-CN",
        "-AppleLanguages", "(zh-Hans)", "-AppleLocale", "zh_CN",
    ]

    private func openSubscriptionPage() {
        let settingsTab = element("bottom-tab-settings")
        XCTAssertTrue(settingsTab.waitForExistence(timeout: 10))
        settingsTab.tap()
        let entry = element("settings-subscription")
        XCTAssertTrue(entry.waitForExistence(timeout: 5), "设置首页有“我的订阅”入口")
        redeemShot("00-settings-entry")
        entry.tap()
        XCTAssertTrue(app.textFields["redeem-code-input"].waitForExistence(timeout: 5), "进入我的订阅页")
    }

    /// 清空输入后输入兑换码并点“兑换”。
    private func redeem(_ code: String) {
        let input = app.textFields["redeem-code-input"]
        // 点在输入框右端，光标落在末尾再逐个删除。
        input.coordinate(withNormalizedOffset: CGVector(dx: 0.97, dy: 0.5)).tap()
        let current = (input.value as? String) ?? ""
        if !current.isEmpty {
            input.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: current.count + 1))
        }
        XCTAssertEqual((input.value as? String) ?? "", "", "输入已清空")
        input.typeText(code)
        element("redeem-code-submit").tap()
    }

    private func waitForError() -> XCUIElement {
        let error = element("redeem-code-input-error")
        XCTAssertTrue(error.waitForExistence(timeout: 5), "显示失败提示")
        return error
    }

    private func redeemShot(_ name: String) {
        let screenshot = XCUIScreen.main.screenshot()
        let attachment = XCTAttachment(screenshot: screenshot)
        attachment.name = "redeem-\(name)"
        attachment.lifetime = .keepAlways
        add(attachment)
        if let dir = ProcessInfo.processInfo.environment["REDCODE_UITEST_SHOTS"], !dir.isEmpty {
            let prefix = UIDevice.current.userInterfaceIdiom == .pad ? "ipad" : "iphone"
            try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
            try? screenshot.pngRepresentation.write(to: URL(fileURLWithPath: "\(dir)/\(prefix)-\(name).png"))
        }
    }

    /// 空态 → 输入自动规范化分组 → 兑换成功（列表出现套餐）→ 各类失败提示。
    func testRedeemEmptySuccessAndFailures() throws {
        launch(with: Self.chineseRedeemFixture)
        openSubscriptionPage()
        XCTAssertTrue(element("subscription-empty").waitForExistence(timeout: 5), "无套餐时显示空态")
        redeemShot("01-empty")

        let input = app.textFields["redeem-code-input"]
        input.tap()
        input.typeText("ok12 abcd-efgh")
        let hint = element("redeem-code-input-hint")
        XCTAssertTrue(hint.waitForExistence(timeout: 3))
        XCTAssertTrue(hint.label.contains("OK12-ABCD-EFGH"), "去空格与 -、转大写、4 位分组：\(hint.label)")
        redeemShot("02-input-normalized")
        element("redeem-code-submit").tap()
        XCTAssertTrue(element("redeem-result-success").waitForExistence(timeout: 5), "兑换成功提示")
        XCTAssertTrue(element("subscription-plan-zh_customer").waitForExistence(timeout: 5), "成功后列表显示套餐")
        redeemShot("03-success")

        let failures: [(String, String)] = [
            ("E40430", "04-not-found"),
            ("E40930", "05-not-started"),
            ("E41031", "06-expired"),
            ("E41032", "07-exhausted"),
            ("E41033", "08-voided"),
            ("E40931", "09-already-redeemed"),
            ("E40932", "10-already-permanent"),
            ("E40933", "11-plan-unavailable"),
            ("E42901", "12-rate-limited"),
            ("E42201", "13-invalid-format"),
            ("E404", "14-server-unsupported"),
            ("NET", "15-network"),
        ]
        var messages: Set<String> = []
        for (code, name) in failures {
            redeem(code)
            let error = waitForError()
            messages.insert(error.label)
            redeemShot(name)
        }
        XCTAssertEqual(messages.count, failures.count, "每种失败的提示各不相同：\(messages)")
    }

    /// 已有套餐 → 兑换时长码顺延 → 兑换长期码后显示“长期”。
    func testRedeemWithExistingPlanExtendsThenPermanent() throws {
        launch(with: Self.chineseRedeemFixture, environment: ["RED_CODE_UI_TESTING_PLANS": "1"])
        openSubscriptionPage()
        XCTAssertTrue(element("subscription-plan-zh_customer").waitForExistence(timeout: 5), "显示已有套餐")
        redeemShot("20-has-plan")
        redeem("OKEXTEND")
        XCTAssertTrue(element("redeem-result-success").waitForExistence(timeout: 5))
        sleep(1)
        redeemShot("21-extended")
        redeem("PERM-0001")
        let permanent = app.descendants(matching: .any).matching(
            NSPredicate(format: "identifier == %@ AND label CONTAINS %@", "subscription-plan-zh_customer", "长期")
        ).firstMatch
        XCTAssertTrue(permanent.waitForExistence(timeout: 5), "长期码兑换后显示长期")
        XCTAssertTrue(element("redeem-result-success").waitForExistence(timeout: 5))
        redeemShot("22-permanent")
    }
}
