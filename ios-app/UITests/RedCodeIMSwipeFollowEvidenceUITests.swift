import XCTest

/// 聊天页分组 tab 左右滑跟手的取证用例：只在设置了 `RC_SWIPE_EVIDENCE_DIR`（截图输出目录）时运行，
/// 依赖已登录的 Debug 模拟器会话与真实后端的会话列表，默认（含 CI）全部跳过。
/// 运行：`TEST_RUNNER_RC_SWIPE_EVIDENCE_DIR=<目录> TEST_RUNNER_RC_SWIPE_API=<https://…> xcodebuild test …`
final class RedCodeIMSwipeFollowEvidenceUITests: XCTestCase {
    private var outDir: String!
    private var app: XCUIApplication!

    override func setUpWithError() throws {
        continueAfterFailure = false
        guard let dir = ProcessInfo.processInfo.environment["RC_SWIPE_EVIDENCE_DIR"], !dir.isEmpty else {
            throw XCTSkip("未设置 RC_SWIPE_EVIDENCE_DIR，跳过取证用例")
        }
        outDir = dir
        try FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)
        addUIInterruptionMonitor(withDescription: "Notification Permission") { alert in
            for name in ["允许", "Allow", "不允许"] where alert.buttons[name].exists {
                alert.buttons[name].tap()
                return true
            }
            return false
        }
        app = XCUIApplication()
        if let api = ProcessInfo.processInfo.environment["RC_SWIPE_API"], !api.isEmpty {
            app.launchEnvironment["REDCODE_API_BASE_URL"] = api
            app.launchEnvironment["REDCODE_WS_URL"] = api.replacingOccurrences(of: "https://", with: "wss://") + "/ws"
        }
        app.launch()
        XCTAssertTrue(app.buttons["bottom-tab-chats"].firstMatch.waitForExistence(timeout: 20))
        app.buttons["bottom-tab-chats"].firstMatch.tap() // 触发可能的系统弹窗打断监视器
        sleep(2)
    }

    private func folderButton(_ title: String) -> XCUIElement {
        app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat-folder-' AND label BEGINSWITH %@", title)).firstMatch
    }

    private func shot(_ name: String) {
        let data = XCUIScreen.main.screenshot().pngRepresentation
        FileManager.default.createFile(atPath: "\(outDir!)/\(name).png", contents: data)
    }

    private func point(_ x: CGFloat, _ y: CGFloat) -> XCUICoordinate {
        app.coordinate(withNormalizedOffset: CGVector(dx: x, dy: y))
    }

    /// 拖动到 `toX` 后手指停住 `hold` 秒（期间在另一线程连续截图），然后松手。
    private func dragAndHold(from: CGFloat, to: CGFloat, hold: TimeInterval, prefix: String) {
        var stop = false
        let external = ProcessInfo.processInfo.environment["RC_SWIPE_EXTERNAL_SHOT"] == "1"
        let group = DispatchGroup()
        group.enter()
        DispatchQueue.global().async {
            // 按下 + 拖动约 0.1s + 慢速移动，留出时间再开始截图。
            Thread.sleep(forTimeInterval: 1.2)
            var i = 0
            // 外部取证（simctl 截图）时不在用例里并发截图，避免拖慢模拟器、拖不到位。
            while !stop, i < 6, !external {
                let data = XCUIScreen.main.screenshot().pngRepresentation
                FileManager.default.createFile(atPath: "\(self.outDir!)/\(prefix)-\(i).png", contents: data)
                i += 1
                Thread.sleep(forTimeInterval: 0.3)
            }
            group.leave()
        }
        point(from, 0.6).press(forDuration: 0.05, thenDragTo: point(to, 0.6), withVelocity: .fast, thenHoldForDuration: hold)
        stop = true
        group.wait()
    }

    func testFolderFollowAndSnap() throws {
        shot("00-idle")
        // 拖到约一半并停住：胶囊在“全部 / 未读”之间，列表各露一半，松手后因未过半弹回。
        dragAndHold(from: 0.92, to: 0.40, hold: 3.0, prefix: "01-half")
        sleep(1)
        shot("02-bounced-back")
        // 拖过一半松手：吸附到下一个分组。
        point(0.92, 0.6).press(forDuration: 0.05, thenDragTo: point(0.08, 0.6), withVelocity: .slow, thenHoldForDuration: 0.1)
        sleep(1)
        shot("03-snapped-next")
        // 甩一下：短距离高速度也吸附。
        point(0.85, 0.6).press(forDuration: 0.05, thenDragTo: point(0.55, 0.6), withVelocity: 2500.0, thenHoldForDuration: 0)
        sleep(1)
        shot("04-flick-next")
    }

    /// 点击 tab 平滑过渡：点击后立刻连续截图。
    func testTapTabAnimates() throws {
        folderButton("私聊").tap()
        for i in 0 ..< 3 {
            shot("05-tap-\(i)")
        }
        sleep(1)
        shot("06-tap-done")
    }

    /// 边界：在最后一个分组往外（向左）滑，仍按旧逻辑松手后切到下一个底部 Tab。
    func testBoundarySwipeStillSwitchesMainTab() throws {
        folderButton("群组").tap()
        sleep(1)
        shot("07-last-folder")
        dragAndHold(from: 0.92, to: 0.40, hold: 1.0, prefix: "08-boundary-mid")
        sleep(1)
        shot("09-boundary-after-release")
    }

    // MARK: 底部主 tab 跟手（第二步）

    private func tabButton(_ id: String) -> XCUIElement { app.buttons["bottom-tab-\(id)"].firstMatch }

    /// 联系人页横滑到一半停住：整页各露一半、胶囊在中间；未过半松手弹回；过半松手吸附。
    func testTabFollowFromContacts() throws {
        tabButton("contacts").tap()
        sleep(2)
        shot("20-contacts-idle")
        dragAndHold(from: 0.92, to: 0.40, hold: 4.0, prefix: "21-tab-half")
        sleep(1)
        shot("22-tab-bounced-back")
        point(0.92, 0.6).press(forDuration: 0.05, thenDragTo: point(0.08, 0.6), withVelocity: .slow, thenHoldForDuration: 0.1)
        sleep(1)
        shot("23-tab-snapped-settings")
    }

    /// 点击底部 tab：配合 simctl 录屏抽帧看中间帧；这里只负责点（设置 / 我的页给整页设了 accessibilityIdentifier，会盖掉底栏项自己的标识，所以只点一次）。
    func testTapBottomTabAnimates() throws {
        sleep(3)
        tabButton("settings").tap()
        sleep(2)
    }

    /// 点底部 tab 取证（配合 simctl 录屏）：聊天 → 我的（不相邻，跳 3 页）→ 设置（相邻）→ 聊天（不相邻，向左）。
    /// 设置 / 我的页的整页标识会盖掉底栏项标识，所以除第一步外按底栏槽位的归一化坐标点。
    func testTapTabSequenceForRecording() throws {
        func slot(_ index: Int) -> XCUICoordinate { point([0.207, 0.403, 0.598, 0.794][index], 0.944) }
        tabButton("chats").tap()
        sleep(3)
        slot(3).tap()
        sleep(3)
        slot(2).tap()
        sleep(3)
        slot(0).tap()
        sleep(3)
        slot(1).tap()
        sleep(3)
    }

    /// 聊天页最后一个分组往外滑：整次交给主 tab 跟手，聊天页与联系人页各露一半。
    func testHandoffFromLastFolderToTab() throws {
        folderButton("群组").tap()
        sleep(1)
        shot("30-last-folder")
        dragAndHold(from: 0.92, to: 0.40, hold: 3.0, prefix: "31-handoff-half")
        sleep(1)
        shot("32-handoff-after-release")
    }

    /// 第一个 tab 的第一个分组往右拉、最后一个 tab 往左拉：不跟手、不切换。
    func testOutwardAtEdgesDoesNothing() throws {
        folderButton("全部").tap()
        sleep(1)
        dragAndHold(from: 0.10, to: 0.60, hold: 2.0, prefix: "40-first-outward")
        sleep(1)
        shot("41-first-after")
        tabButton("mine").tap()
        sleep(2)
        dragAndHold(from: 0.92, to: 0.40, hold: 2.0, prefix: "42-last-outward")
        sleep(1)
        shot("43-last-after")
    }
}
