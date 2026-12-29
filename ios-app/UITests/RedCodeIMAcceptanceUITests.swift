import XCTest

/// 逐页走查（连真实后端，不使用 RED_CODE_UI_TESTING 夹具）。
/// 账号通过 REDCODE_ACC_USER / REDCODE_ACC_PASS 传入（xcodebuild 用 TEST_RUNNER_ 前缀），缺失则跳过。
/// 截图写到 /tmp/ios-acc/，序号跨测试方法递增（持久化在 /tmp/ios-acc/.seq）。
final class RedCodeIMAcceptanceUITests: XCTestCase {
    private var app: XCUIApplication!
    private let outDir = ProcessInfo.processInfo.environment["REDCODE_ACC_OUT"] ?? "/tmp/ios-acc"
    private let stringsRoot = ProcessInfo.processInfo.environment["REDCODE_ACC_STRINGS"] ?? "ios-app/Sources/RedCodeFeatures/Resources"
    private var lang: String { ProcessInfo.processInfo.environment["REDCODE_ACC_LANG"] ?? "es" }
    private var notes: [String] = []

    // MARK: - setup

    override func setUpWithError() throws {
        continueAfterFailure = true
        try FileManager.default.createDirectory(atPath: outDir + "/debug", withIntermediateDirectories: true)
        app = XCUIApplication()
        addUIInterruptionMonitor(withDescription: "Notification Permission") { alert in
            for name in ["Allow", "允许", "Permitir", "以后", "Not Now", "Ahora no"] where alert.buttons[name].exists {
                alert.buttons[name].tap()
                return true
            }
            return false
        }
    }

    /// D06 会先退出登录；无论用例是否中途失败，收尾时都重新登录，避免把后续用例留在登录页。
    private var reloginInTeardown = false

    override func tearDownWithError() throws {
        if reloginInTeardown {
            reloginInTeardown = false
            app.terminate()
            try? testA01_Login()
        }
        let text = notes.joined(separator: "\n")
        if !text.isEmpty {
            let path = outDir + "/notes.log"
            let old = (try? String(contentsOfFile: path, encoding: .utf8)) ?? ""
            try? (old + text + "\n").write(toFile: path, atomically: true, encoding: .utf8)
        }
    }

    private func credentials() throws -> (String, String) {
        let env = ProcessInfo.processInfo.environment
        guard let u = env["REDCODE_ACC_USER"], let p = env["REDCODE_ACC_PASS"], !u.isEmpty, !p.isEmpty else {
            throw XCTSkip("缺少 REDCODE_ACC_USER / REDCODE_ACC_PASS")
        }
        return (u, p)
    }

    // MARK: - strings

    private lazy var table: [String: String] = {
        var result: [String: String] = [:]
        for l in ["en", lang] {
            let dir = "\(stringsRoot)/\(l).lproj"
            for f in (try? FileManager.default.contentsOfDirectory(atPath: dir)) ?? [] where f.hasSuffix(".strings") {
                if let d = NSDictionary(contentsOfFile: "\(dir)/\(f)") as? [String: String] {
                    result.merge(d) { _, new in new }
                }
            }
        }
        return result
    }()

    /// 取当前语言文案；找不到 key 时返回 key 本身。
    private func L(_ key: String) -> String { table[key] ?? key }

    // MARK: - screenshots / logging

    private func nextSeq() -> Int {
        let path = outDir + "/.seq"
        let n = (Int((try? String(contentsOfFile: path, encoding: .utf8)) ?? "0") ?? 0) + 1
        try? String(n).write(toFile: path, atomically: true, encoding: .utf8)
        return n
    }

    @discardableResult
    private func shot(_ name: String) -> String {
        let n = nextSeq()
        let file = String(format: "%@/%02d_%@.png", outDir, n, name)
        let shot = XCUIScreen.main.screenshot()
        try? shot.pngRepresentation.write(to: URL(fileURLWithPath: file))
        let att = XCTAttachment(screenshot: shot)
        att.name = name
        att.lifetime = .keepAlways
        add(att)
        return file
    }

    private func note(_ s: String) {
        print("[ACC] \(s)")
        notes.append(s)
    }

    private func dump(_ name: String) {
        let n = (Int((try? String(contentsOfFile: outDir + "/.seq", encoding: .utf8)) ?? "0") ?? 0)
        let path = String(format: "%@/debug/%02d_%@.txt", outDir, n, name)
        try? app.debugDescription.write(toFile: path, atomically: true, encoding: .utf8)
    }

    /// 一个页面：执行 body，返回 false 视为未到达；无论如何都截图并记录。
    private func page(_ name: String, _ body: () -> Bool) {
        let ok = body()
        shot(name + (ok ? "" : "_UNREACHED"))
        dump(name)
        if !ok { note("未能到达: \(name)") } else { note("OK: \(name)") }
    }

    // MARK: - element helpers

    /// 所有 Tab 根页同时存在于层级中，所以优先取“可点击”的匹配；最多轮询约 2 秒，找不到则退回 firstMatch。
    private func resolve(_ query: XCUIElementQuery) -> XCUIElement {
        for i in 0..<4 {
            if let hit = query.allElementsBoundByIndex.first(where: { $0.exists && $0.isHittable }) { return hit }
            if i < 3 { usleep(500_000) }
        }
        return query.firstMatch
    }

    private func any(_ label: String, exact: Bool = false) -> XCUIElement {
        let pred = exact
            ? NSPredicate(format: "label == %@ OR identifier == %@", label, label)
            : NSPredicate(format: "label BEGINSWITH %@ OR label CONTAINS %@ OR identifier == %@", label, label, label)
        return resolve(app.descendants(matching: .any).matching(pred))
    }

    private func byId(_ id: String) -> XCUIElement {
        resolve(app.descendants(matching: .any).matching(identifier: id))
    }

    @discardableResult
    private func tap(_ el: XCUIElement, wait: TimeInterval = 6) -> Bool {
        guard el.waitForExistence(timeout: wait) else { return false }
        if el.isHittable { el.tap() } else {
            el.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).tap()
        }
        return true
    }

    @discardableResult
    private func tapKey(_ key: String, wait: TimeInterval = 6) -> Bool {
        tap(any(L(key)), wait: wait)
    }

    private func scrollToFind(_ el: XCUIElement, maxSwipes: Int = 5) -> Bool {
        if el.exists && el.isHittable { return true }
        for _ in 0..<maxSwipes {
            app.swipeUp()
            if el.exists && el.isHittable { return true }
        }
        return false
    }

    /// v4 外壳 Tab 根页顶栏左侧的按钮（聊天：编辑 / 完成；联系人：扫一扫；我的：我的二维码）位置与返回按钮相同，但不是返回。
    private static let rootLeadingButtonIDs: Set<String> = [
        "contacts.scan", "mine-my-qr-code", "chats-edit", "chats-edit-done",
    ]

    /// 子页自定义返回按钮：左上角 48x48 的按钮（identifier 不稳定，label 为“Volver a …”）。
    private func backButton() -> XCUIElement {
        for _ in 0..<3 {
            for b in app.buttons.allElementsBoundByIndex where b.exists && b.isHittable {
                if Self.rootLeadingButtonIDs.contains(b.identifier) { continue }
                let f = b.frame
                if f.minX < 24 && f.minY > 15 && f.minY < 130 && f.width < 70 { return b }
            }
            usleep(400_000)
        }
        return app.buttons["__no_back__"]
    }

    private func goBack() {
        let b = backButton()
        if b.exists { b.tap(); return }
        let nb = app.navigationBars.buttons.element(boundBy: 0)
        if nb.exists && nb.isHittable { nb.tap() }
    }

    private func tabBarVisible() -> Bool {
        any(L("nav_me"), exact: true).exists && any(L("nav_chats"), exact: true).exists
    }

    /// 返回到某个 Tab 根页（子页的返回按钮 identifier 为 chevron.left；底栏在子页中仍可见）。
    private func backToRoot() {
        for _ in 0..<6 {
            if !backButton().exists { return }
            goBack()
            sleep(1)
        }
    }

    /// v4 外壳底栏：聊天 / 联系人 / 设置 / 我的。按标识点底栏项（Tab 根页的顶栏标题与 Tab 文案相同，按文案会点到标题）。
    private static let tabIDs = [
        "nav_chats": "bottom-tab-chats",
        "nav_contacts": "bottom-tab-contacts",
        "settings": "bottom-tab-settings",
        "nav_me": "bottom-tab-mine",
    ]

    private func openTab(_ key: String) -> Bool {
        backToRoot()
        // 聊天页选择模式下底栏隐藏、操作按钮在顶栏，先点“完成”退出才能切 Tab。
        let done = app.buttons["chats-edit-done"]
        if done.exists && done.isHittable { done.tap(); sleep(1) }
        let ok = Self.tabIDs[key].map { tap(byId($0)) } ?? tap(any(L(key), exact: true))
        sleep(1)
        return ok
    }

    /// 聊天页右上角“+”菜单（新建聊天 / 新建群组 / 添加好友 / 扫一扫）。
    private func openChatsPlusMenu() -> Bool {
        guard openTab("nav_chats"), tap(byId("chats-plus")) else { return false }
        settle(1)
        return true
    }

    /// 点遮罩关闭“+”菜单。
    private func dismissChatsPlusMenu() {
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.15, dy: 0.6)).tap()
        settle(1)
    }

    private func launchLoggedIn() throws {
        _ = try credentials()
        app.launchArguments = []
        app.launch()
        sleep(2)
        app.tap() // 触发中断监视器（如有系统弹窗）
    }

    private func clearField(_ el: XCUIElement) {
        let v = "\(el.value ?? "")"
        if v.isEmpty || v == "Contraseña" || v == "Cuenta" || v == el.label || v == (el.placeholderValue ?? "\u{0}") { return }
        focus(el)
        note("clearField value=\(v)")
        el.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: v.count + 2))
    }

    /// 密码框偶发拿不到键盘焦点：先点两次，仍不行就点“显示”切成明文输入框再输入。
    private func typePassword(_ pw: XCUIElement, _ pass: String) {
        func focused(_ q: XCUIElementQuery) -> Bool {
            q.matching(NSPredicate(format: "hasKeyboardFocus == 1")).count > 0
        }
        pw.tap(); sleep(1)
        if !focused(app.secureTextFields) { pw.tap(); sleep(1) }
        if focused(app.secureTextFields) {
            clearField(pw); pw.typeText(pass); return
        }
        note("密码框拿不到键盘焦点，改用“显示”明文输入")
        let toggle = app.buttons[L("show")]
        if toggle.exists { toggle.tap(); sleep(1) }
        let plain = app.textFields["auth.password.input"]
        plain.tap(); sleep(1)
        plain.typeText(pass)
    }

    private func dismissSystemDialogs() {
        let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for name in ["以后", "Not Now", "Ahora no", "Más tarde"] {
            let b = sb.buttons[name]
            if b.waitForExistence(timeout: 2) { shot("system_save_password_dialog"); b.tap(); note("已关闭系统“保存密码”弹窗"); return }
        }
    }

    private func tapTop(_ label: String) -> Bool {
        let q = app.descendants(matching: .any).matching(NSPredicate(format: "label == %@", label))
        let hits = q.allElementsBoundByIndex.filter { $0.exists && $0.isHittable }.sorted { $0.frame.minY < $1.frame.minY }
        guard let el = hits.first else { return false }
        el.tap(); return true
    }

    private func settle(_ s: UInt32 = 2) { sleep(s) }

    // MARK: - 01 登录

    func testA01_Login() throws {
        let (user, pass) = try credentials()
        app.launch()
        sleep(3)
        if !app.buttons["auth.submit"].exists, any(L("nav_me"), exact: true).exists {
            note("A01 启动时已登录，先退出")
            performLogout()
            app.terminate(); app.launch(); sleep(3)
        }
        page("login_page") { byId("auth.submit").waitForExistence(timeout: 15) }
        dump("login_hierarchy")

        // 语言入口已隐藏：确认登录页没有 auth.language 入口。
        page("login_no_language_entry") {
            let exists = app.descendants(matching: .any).matching(identifier: "auth.language").count > 0
            note("登录页是否仍有语言入口 auth.language: \(exists)")
            return !exists
        }

        page("login_filled_agreed") {
            let acc = app.textFields["auth.account.input"]
            guard acc.waitForExistence(timeout: 5) else { return false }
            acc.tap(); clearField(acc); acc.typeText(user)
            let pw = app.secureTextFields["auth.password.input"]
            guard pw.waitForExistence(timeout: 5) else { return false }
            typePassword(pw, pass)
            note("密码框字符数=\("\(byId("auth.password.input").value ?? "")".count)（期望 \(pass.count)）")
            // 收起键盘
            let heading = byId("auth.heading")
            if heading.exists { heading.tap() }
            for _ in 0..<4 {
                let toggle = byId("auth.terms.toggle")
                guard toggle.waitForExistence(timeout: 5) else { return false }
                if "\(toggle.value ?? "")" == "1" { return true }
                toggle.tap()
                sleep(1)
                app.swipeDown() // 收起键盘
                sleep(1)
            }
            return "\(byId("auth.terms.toggle").value ?? "")" == "1"
        }

        page("login_submit_result") {
            // 窄屏上键盘可能没收起（点标题无效），此时用键盘的 Go 键提交。
            let goKey = app.keyboards.buttons["Go"]
            if !app.buttons["auth.submit"].isHittable, goKey.exists, goKey.isHittable {
                goKey.tap()
            } else {
                guard tap(byId("auth.submit")) else { return false }
            }
            sleep(2)
            // 通知权限弹窗（SpringBoard）
            let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            for name in ["Allow", "允许", "Permitir"] {
                let b = sb.alerts.buttons[name]
                if b.waitForExistence(timeout: 4) { shot("notification_permission_alert"); b.tap(); break }
            }
            // 协议确认弹窗
            let confirm = byId("auth.terms-prompt.confirm")
            if confirm.waitForExistence(timeout: 2) { shot("terms_prompt"); confirm.tap() }
            let ok = any(L("nav_chats"), exact: true).waitForExistence(timeout: 25)
            dismissSystemDialogs()
            return ok
        }
        let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for name in ["Allow", "允许", "Permitir"] {
            let b = sb.alerts.buttons[name]
            if b.waitForExistence(timeout: 3) { shot("notification_permission_alert2"); b.tap(); break }
        }
        dismissSystemDialogs()
        settle(2)
    }

    // MARK: - 02 聊天

    func testA02_ChatAndSearch() throws {
        try launchLoggedIn()
        page("chat_list") { openTab("nav_chats") && byId("chat.home.list").waitForExistence(timeout: 15) }
        page("global_search") {
            guard tap(byId("chat-search")) else { return false }
            settle(1)
            return true
        }
        backToRootViaCancel()
        page("favorites_row") { any(L("chat_favorite_chat")).waitForExistence(timeout: 5) }
    }

    private func backToRootViaCancel() {
        let cancel = any(L("chat_cancel"), exact: true)
        if cancel.exists { cancel.tap(); settle(1); return }
        backToRoot()
    }

    func testA03_FavoritesChat() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("favorites_row_opened") {
            guard tap(any(L("chat_favorite_chat"))) else { return false }
            settle(2)
            return true
        }
        // 该账号无好友/会话：找不到聊天输入框则记录。
        page("chat_composer_probe") {
            let ok = byId("chat.composer.input").waitForExistence(timeout: 3)
            if !ok { note("Favoritos 行打开的是“我的收藏”列表页，没有聊天输入框；账号无其它会话，无法验证输入区/＋/表情/语音/长按菜单") }
            return ok
        }
    }

    // MARK: - 03 联系人 / 发现

    func testA04_Contacts() throws {
        try launchLoggedIn()
        page("contacts_tab") { openTab("nav_contacts") }
        page("contacts_new_friends") {
            guard tap(byId("contacts.new-friends")) else { return false }
            settle(2); return true
        }
        backToRoot()
        _ = openTab("nav_contacts")
        page("contacts_group_directory") {
            guard tap(byId("contacts.group-directory")) else { return false }
            settle(2); return true
        }
        backToRoot()
        _ = openTab("nav_contacts")
        page("contacts_more_menu") {
            guard tap(byId("contacts.more")) else { return false }
            settle(1); return true
        }
        page("add_friend_page") {
            let ok = tapTop(L("contacts_add_friend"))
            settle(2); return ok
        }
        backToRoot()
        _ = openTab("nav_contacts")
        page("create_group_page") {
            var ok = tap(byId("contacts.create-group"), wait: 2)
            if !ok, tap(byId("contacts.more")) { ok = tap(any(L("create_group"))) }
            settle(2); return ok
        }
        backToRoot()
    }

    /// 原“发现”Tab 的两个入口（v4 外壳）：扫一扫在聊天页“+”菜单与联系人页顶栏，我的二维码在“我的”页。
    func testA05_Discover() throws {
        try launchLoggedIn()
        page("chats_plus_menu") { openChatsPlusMenu() }
        page("discover_scan") {
            guard tap(byId("chats-plus-scan")) else { return false }
            settle(2)
            let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            let b = sb.alerts.buttons.element(boundBy: 1)
            if b.waitForExistence(timeout: 2) { b.tap() }
            return true
        }
        backToRoot()
        _ = openTab("nav_contacts")
        page("contacts_scan") {
            guard tap(byId("contacts.scan")) else { return false }
            settle(2); return true
        }
        backToRoot()
        _ = openTab("nav_me")
        page("discover_my_qr") {
            guard tap(byId("mine-my-qr-code")) else { return false }
            settle(3); return true
        }
        backToRoot()
    }

    // MARK: - 04 我的

    /// 内容区（排除顶栏与底部导航）里 label 以文案开头的可点击元素；找不到就上滑。
    private func mineRow(_ key: String) -> Bool {
        let title = L(key)
        for attempt in 0..<6 {
            let q = app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH %@", title))
            let hits = q.allElementsBoundByIndex.filter {
                $0.exists && $0.isHittable && $0.frame.minY > 100 && $0.frame.maxY < max(790, app.windows.firstMatch.frame.height - 20) && $0.frame.width > 100
            }
            if let el = hits.first { el.tap(); settle(3); return true }
            if attempt < 5 { app.swipeUp() }
        }
        return false
    }

    func testA06_Mine() throws {
        try launchLoggedIn()
        page("mine_tab") { openTab("nav_me") }
        page("profile_page") { tap(byId("mine-profile")) }
        backToRoot()
        _ = openTab("nav_me")
        page("account_security") { mineRow("account_security") }
        page("login_devices") { mineRow("login_devices") }
        goBackKeep()
        page("login_history") { mineRow("login_history") }
        goBackKeep()
        page("blocked_users") { mineRow("blocked_users") }
        backToRoot()
    }

    private func goBackKeep() { goBack(); settle(1) }

    func testA07_Settings() throws {
        try launchLoggedIn()
        _ = openTab("nav_me")
        page("settings_page") { openTab("settings") }
        page("settings_no_language_row") {
            let q = app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH %@", L("language")))
            let present = q.allElementsBoundByIndex.contains { $0.isHittable && $0.frame.minY > 100 && $0.frame.maxY < 790 }
            note("设置页是否仍有语言行: \(present)")
            return !present
        }
        page("settings_notifications") { _ = scrollToFind(any(L("message_notifications"))); return true }
        app.swipeDown(); app.swipeDown(); app.swipeDown()
        page("settings_chat") { mineRow("chat") }
        goBackKeep()
        page("settings_my_stickers") { mineRow("my_stickers") }
        goBackKeep()
        page("settings_version_info") { mineRow("version_information") }
        page("settings_about_scroll") { app.swipeUp(); return true }
        backToRoot()
    }

    // MARK: - 05 与好友聊天（会话列表第二行 pushpeer23832）

    func testA03b_PeerChat() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("peer_chat_open") {
            let rows = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'"))
            _ = rows.firstMatch.waitForExistence(timeout: 10)
            guard let row = rows.allElementsBoundByIndex.first(where: { $0.label.contains("pushpeer") }) else {
                note("会话列表中没有 pushpeer 行：\(rows.allElementsBoundByIndex.map { $0.label })")
                return false
            }
            row.tap(); settle(3)
            return byId("chat.composer.input").waitForExistence(timeout: 10)
        }
        page("peer_chat_send_hola2") {
            let input = byId("chat.composer.input")
            guard input.waitForExistence(timeout: 5) else { return false }
            input.tap()
            input.typeText("hola 2")
            guard tap(byId("chat.composer.send")) else { return false }
            settle(3)
            return app.staticTexts["hola 2"].waitForExistence(timeout: 8)
        }
        page("peer_chat_plus_panel") {
            let ok = tap(byId("composer-more")); settle(1); return ok
        }
        page("peer_chat_emoji_panel") {
            let ok = tap(byId("emoji-toggle")); settle(1); return ok
        }
        page("peer_chat_voice_mode") {
            let ok = tap(byId("composer-voice")); settle(1); return ok
        }
        _ = tap(byId("composer-voice"), wait: 2) // 回键盘模式
        page("peer_chat_message_longpress") {
            _ = app.staticTexts["hola 2"].firstMatch.waitForExistence(timeout: 5)
            guard let msg = app.staticTexts.matching(identifier: "hola 2").allElementsBoundByIndex.filter({ $0.isHittable }).max(by: { $0.frame.minY < $1.frame.minY }) else { return false }
            msg.press(forDuration: 1.2)
            settle(1)
            let items = app.buttons.allElementsBoundByIndex.filter { $0.isHittable }.map { $0.label }
            note("长按后可点按钮: \(items)")
            return any(L("chat_quote"), exact: true).waitForExistence(timeout: 3)
        }
        page("peer_chat_message_action_sheet") {
            guard tap(any(L("chat_message_actions"), exact: true), wait: 3) else { return false }
            settle(1)
            let sheet = byId("message-action-sheet")
            guard sheet.waitForExistence(timeout: 4) else { return false }
            let ids = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-action-'")).allElementsBoundByIndex
            note("菜单项: " + ids.map { "\($0.identifier)=\($0.label)" }.joined(separator: " | "))
            for k in ["chat_copy", "chat_forward", "chat_favorite", "chat_translation_action"] {
                note("菜单含 \(k)(\(L(k))): \(ids.contains { $0.label.contains(L(k)) })")
            }
            return true
        }
        page("peer_chat_translate_disclosure") {
            let t = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-action-' AND label CONTAINS %@", L("chat_translation_action"))).firstMatch
            guard t.waitForExistence(timeout: 3) else { return false }
            t.tap(); settle(2)
            let deepl = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS[c] 'deepl'")).count
            note("披露/翻译界面含 DeepL 的元素数: \(deepl)")
            return true
        }
        page("peer_chat_translate_result") {
            let confirm = app.buttons.allElementsBoundByIndex.filter { $0.isHittable && $0.label == L("chat_translation_action") }
            if let b = confirm.max(by: { $0.frame.minY < $1.frame.minY }) { b.tap() }
            // 首次会先出披露弹窗：先截弹窗，再确认。
            let consent = app.alerts.buttons[L("chat_translation_disclosure_confirm")]
            if consent.waitForExistence(timeout: 4) {
                shot("peer_chat_translate_consent_dialog")
                let deepl = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS[c] 'deepl'")).count
                note("披露弹窗含 DeepL 的元素数: \(deepl)")
                consent.tap(); settle(2)
            }
            // 等译文（真实服务，最多 25 秒）
            for _ in 0..<25 {
                if any(L("chat_translation_collapse"), exact: true).exists || any(L("chat_retry"), exact: true).exists { break }
                sleep(1)
            }
            settle(1)
            let ok = any(L("chat_translation_collapse"), exact: true).exists
            if !ok { note("翻译未出现译文；界面可见文案: \(app.staticTexts.allElementsBoundByIndex.prefix(40).map { $0.label })") }
            return ok
        }
        page("peer_chat_translation_collapsed") {
            guard tap(any(L("chat_translation_collapse"), exact: true), wait: 3) else { return false }
            settle(1); return true
        }
        page("peer_chat_translation_expanded") {
            guard tap(any(L("chat_translation_expand")), wait: 3) else { return false }
            settle(1); return true
        }
        // 把可能残留的弹层关闭
        let cancel = app.buttons.matching(NSPredicate(format: "label == %@", L("chat_cancel"))).firstMatch
        if cancel.exists && cancel.isHittable { cancel.tap(); settle(1) }
        page("peer_chat_info_page") {
            let ok = tap(byId("chat-actions-more")); settle(2); return ok
        }
        page("peer_chat_settings_page") {
            guard tap(byId("chat-settings-open"), wait: 4) else { return false }
            settle(2); return true
        }
        goBack(); settle(1)
        page("peer_chat_search_history_page") {
            guard tap(byId("chat-search-open"), wait: 4) else { return false }
            settle(2); return true
        }
        backToRoot()
    }


    // MARK: - 第二轮补测

    /// 打开与 pushpeer 的私聊（会话列表行）。
    private func openPeerChat() -> Bool {
        _ = openTab("nav_chats")
        let rows = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'"))
        _ = rows.firstMatch.waitForExistence(timeout: 10)
        guard let row = rows.allElementsBoundByIndex.first(where: { $0.label.contains("pushpeer") }) else { return false }
        row.tap(); settle(3)
        return byId("chat.composer.input").waitForExistence(timeout: 10)
    }

    func testB01_Bubbles() throws {
        try launchLoggedIn()
        page("b01_peer_chat_bottom") { openPeerChat() }
        for i in 1...6 {
            app.swipeDown(velocity: .slow)
            settle(1)
            shot("b01_peer_chat_scroll_up_\(i)")
        }
    }


    private func chatRow(containing name: String) -> XCUIElement? {
        let rows = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'"))
        _ = rows.firstMatch.waitForExistence(timeout: 10)
        return rows.allElementsBoundByIndex.first(where: { $0.label.contains(name) })
    }

    private func buttonLabels() -> [String] {
        app.buttons.allElementsBoundByIndex.filter { $0.exists && $0.isHittable }.map { $0.label }
    }

    func testB02_ChatListActions() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("b02_chat_list") { chatRow(containing: "pushpeer") != nil }
        page("b02_row_context_menu") {
            guard let row = chatRow(containing: "pushpeer") else { return false }
            row.press(forDuration: 1.2); settle(1)
            note("长按菜单按钮: \(buttonLabels())")
            return any(L("chat_archive"), exact: true).exists
        }
        page("b02_row_context_pin_done") {
            let ok = tap(any(L("chat_pin"), exact: true), wait: 3); settle(2)
            note("置顶后行标签: \(chatRow(containing: "pushpeer")?.label ?? "nil")")
            return ok
        }
        page("b02_row_context_notifications_submenu") {
            guard let row = chatRow(containing: "pushpeer") else { return false }
            row.press(forDuration: 1.2); settle(1)
            note("置顶后长按菜单: \(buttonLabels())")
            let ok = tap(any(L("chat_notifications"), exact: true), wait: 3); settle(1)
            note("通知子菜单: \(buttonLabels())")
            return ok
        }
        // 恢复：通知=全部（若子菜单已展开），再取消置顶。
        if tap(any(L("chat_notify_all"), exact: true), wait: 2) { settle(1) }
        if let row = chatRow(containing: "pushpeer") {
            row.press(forDuration: 1.2); settle(1)
            if tap(any(L("chat_unpin"), exact: true), wait: 3) { settle(2) }
        }
        page("b02_after_unpin") { chatRow(containing: "pushpeer") != nil }
        page("b02_row_swipe_actions") {
            guard let row = chatRow(containing: "pushpeer") else { return false }
            row.swipeLeft(); settle(1)
            note("左滑按钮: \(buttonLabels())")
            return any(L("chat_archive"), exact: true).exists
        }
        // 撤销条 6 秒自动消失，而 page() 的 dump 很慢：这里手工截图后立刻点撤销。
        guard tap(any(L("chat_archive"), exact: true), wait: 3) else { note("未能点到归档"); return }
        let undoShown = app.descendants(matching: .any)["archive-undo"].waitForExistence(timeout: 3)
        shot("b02_archive_undo_bar" + (undoShown ? "" : "_UNREACHED"))
        note(undoShown ? "OK: b02_archive_undo_bar" : "未能到达: b02_archive_undo_bar")
        if undoShown { app.buttons[L("chat_undo")].tap() }
        page("b02_archive_restored") {
            settle(3)
            return chatRow(containing: "pushpeer") != nil
        }
    }

    func testB03_ChatInfo() throws {
        try launchLoggedIn()
        _ = openPeerChat()
        page("b03_chat_info") { let ok = tap(byId("chat-actions-more")); settle(2); return ok }
        page("b03_muted_on") {
            let t = byId("chat-info-muted-toggle")
            let ok = tap(t, wait: 4); settle(2)
            note("静音开关值: \(t.value ?? "nil")")
            return ok
        }
        page("b03_pinned_on") {
            let t = byId("chat-info-pinned-toggle")
            let ok = tap(t, wait: 4); settle(2)
            note("置顶开关值: \(t.value ?? "nil")")
            return ok
        }
        // 恢复
        _ = tap(byId("chat-info-muted-toggle"), wait: 3); settle(2)
        _ = tap(byId("chat-info-pinned-toggle"), wait: 3); settle(2)
        page("b03_restored") {
            note("恢复后 静音=\(byId("chat-info-muted-toggle").value ?? "nil") 置顶=\(byId("chat-info-pinned-toggle").value ?? "nil")")
            return true
        }
        page("b03_clear_history_confirm") {
            let b = byId("clear-history-action")
            _ = scrollToFind(b)
            let ok = tap(b, wait: 4); settle(1)
            return ok && app.alerts.firstMatch.waitForExistence(timeout: 4)
        }
        let cancel = app.alerts.buttons[L("chat_cancel")]
        if cancel.exists { cancel.tap(); settle(1) }
        page("b03_after_cancel") { true }
    }

    func testB04_GroupChat() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("b04_group_open") {
            guard let row = chatRow(containing: "Grupo QA") else { note("列表无 Grupo QA"); return false }
            row.tap(); settle(3)
            return byId("chat.composer.input").waitForExistence(timeout: 10)
        }
        page("b04_group_settings") {
            let ok = tap(byId("chat.group-settings"), wait: 5); settle(2); return ok
        }
        page("b04_group_clear_entry") {
            let row = any(L("chat_clear_history"))
            let ok = scrollToFind(row); settle(1); return ok
        }
        page("b04_group_clear_confirm") {
            guard tap(any(L("chat_clear_history"))) else { return false }
            settle(1)
            return app.alerts.firstMatch.waitForExistence(timeout: 4)
        }
        if ProcessInfo.processInfo.environment["REDCODE_ACC_CLEAR_GROUP"] == "1" {
            page("b04_group_clear_done") {
                let c = app.alerts.buttons[L("chat_clear")]
                guard c.waitForExistence(timeout: 3) else { return false }
                c.tap(); settle(3); return true
            }
        } else {
            let cancel = app.alerts.buttons[L("chat_cancel")]
            if cancel.exists { cancel.tap(); settle(1) }
        }
    }

    func testB05_EditedMarker() throws {
        try launchLoggedIn()
        _ = openPeerChat()
        let stamp = Int(Date().timeIntervalSince1970) % 10000
        let text = "para editar \(stamp)"
        page("b05_sent_for_edit") {
            let input = byId("chat.composer.input")
            input.tap(); input.typeText(text)
            guard tap(byId("chat.composer.send")) else { return false }
            settle(3)
            return app.staticTexts[text].waitForExistence(timeout: 8)
        }
        page("b05_edit_bar") {
            guard let msg = app.staticTexts.matching(identifier: text).allElementsBoundByIndex.filter({ $0.isHittable }).last else { return false }
            msg.press(forDuration: 1.2); settle(1)
            _ = tap(any(L("chat_message_actions"), exact: true), wait: 3); settle(1)
            guard tap(any(L("chat_edit"), exact: true), wait: 4) else { return false }
            settle(1)
            return byId("message-edit-bar").waitForExistence(timeout: 4)
        }
        page("b05_edited_shown") {
            let input = byId("chat.composer.input")
            input.tap()
            let v = "\(input.value ?? "")"
            input.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: v.count + 2))
            input.typeText("\(text) editado")
            guard tap(any(L("chat_save"), exact: true), wait: 4) else { return false }
            settle(3)
            return any(L("chat_message_edited"), exact: true).waitForExistence(timeout: 6)
        }
        app.terminate(); app.launch(); sleep(3)
        _ = openPeerChat()
        page("b05_edited_after_relaunch") {
            settle(2)
            return any(L("chat_message_edited"), exact: true).exists
        }
    }

    func testB06_TranslateAutoScroll() throws {
        try launchLoggedIn()
        _ = openPeerChat()
        page("b06_before_translate") {
            // 最后一条消息：取可见的、y 最大的 staticText（排除输入框与导航）。
            let texts = app.staticTexts.allElementsBoundByIndex.filter { $0.isHittable && $0.frame.minY > 150 && $0.frame.maxY < 760 }
            guard let last = texts.max(by: { $0.frame.minY < $1.frame.minY }) else { return false }
            note("翻译目标消息: \(last.label)")
            last.press(forDuration: 1.2); settle(1)
            return tap(any(L("chat_message_actions"), exact: true), wait: 3)
        }
        page("b06_action_sheet") {
            settle(1)
            return tap(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-action-' AND label CONTAINS %@", L("chat_translation_action"))).firstMatch, wait: 4)
        }
        page("b06_translate_result") {
            settle(1)
            // 语言对弹窗：原文 Español → 译成 English，再点“翻译”。
            let es = app.buttons.matching(NSPredicate(format: "label == 'Español'")).allElementsBoundByIndex.filter { $0.isHittable }.sorted { $0.frame.minY < $1.frame.minY }
            es.first?.tap()
            let en = app.buttons.matching(NSPredicate(format: "label == 'English'")).allElementsBoundByIndex.filter { $0.isHittable }.sorted { $0.frame.minY < $1.frame.minY }
            en.last?.tap()
            settle(1)
            shot("b06_pair_dialog_es_to_en")
            let confirmBtn = app.buttons.allElementsBoundByIndex.filter { $0.isHittable && $0.label == L("chat_translation_action") }.max(by: { $0.frame.minY < $1.frame.minY })
            confirmBtn?.tap()
            let consent = app.alerts.buttons[L("chat_translation_disclosure_confirm")]
            if consent.waitForExistence(timeout: 3) { consent.tap(); settle(2) }
            for _ in 0..<25 {
                if any(L("chat_translation_collapse"), exact: true).exists || any(L("chat_retry"), exact: true).exists { break }
                sleep(1)
            }
            settle(2)
            let toggles = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'translation-block-'")).allElementsBoundByIndex
            let comp = byId("chat.composer.input").frame
            for t in toggles where t.exists { note("译文块 frame=\(t.frame) 输入框 frame=\(comp)") }
            return any(L("chat_translation_collapse"), exact: true).exists
        }
    }

    func testB07_Diagnostics() throws {
        try launchLoggedIn()
        _ = openTab("nav_me")
        _ = openTab("settings")
        page("b07_settings_diag_entry") {
            let r = byId("settings-network-diagnostics")
            let ok = scrollToFind(r); settle(1); return ok
        }
        page("b07_settings_diag_page") {
            guard tap(byId("settings-network-diagnostics")) else { return false }
            _ = byId("network-diagnostics-report").waitForExistence(timeout: 15)
            settle(3); return true
        }
        page("b07_diag_scrolled_bottom") {
            for _ in 0..<5 { app.swipeUp() }
            settle(1); return true
        }
        page("b07_diag_copy") {
            let c = any(L("network_diagnostics_copy"))
            let ok = tap(c, wait: 3); settle(1); return ok
        }
        backToRoot()
    }

    func testB08_LoginDiagnostics() throws {
        try launchLoggedIn()
        performLogout()
        page("b08_login_diag_entry") {
            for _ in 0..<2 { app.swipeUp() }
            return byId("auth.network-diagnostics").waitForExistence(timeout: 10)
        }
        page("b08_login_diag_page") {
            guard tap(byId("auth.network-diagnostics")) else { return false }
            _ = byId("network-diagnostics-report").waitForExistence(timeout: 15)
            settle(3); return true
        }
        page("b08_login_diag_scrolled_bottom") {
            for _ in 0..<5 { app.swipeUp() }
            settle(1); return true
        }
        page("b08_login_diag_copy") {
            let ok = tap(any(L("network_diagnostics_copy")), wait: 3); settle(1); return ok
        }
    }


    /// 关键页面一遍（窄屏 / 大字体复用）：聊天列表、聊天详情各类气泡、聊天信息、群聊、我的、设置、网络诊断。
    func testB09_KeyPages() throws {
        try launchLoggedIn()
        page("b09_chat_list") { openTab("nav_chats") && byId("chat.home.list").waitForExistence(timeout: 15) }
        page("b09_peer_chat_bottom") { openPeerChat() }
        for i in 1...4 {
            app.swipeDown(velocity: .slow); settle(1)
            shot("b09_peer_chat_up_\(i)")
        }
        // 滚回底部后进聊天信息
        for _ in 0..<6 { app.swipeUp(velocity: .fast) }
        page("b09_chat_info") { let ok = tap(byId("chat-actions-more")); settle(2); return ok }
        goBack(); settle(2); goBack(); settle(2)
        page("b09_group_chat") {
            guard let row = chatRow(containing: "Grupo QA") else { return false }
            row.tap(); settle(3)
            return byId("chat.composer.input").waitForExistence(timeout: 10)
        }
        page("b09_group_settings") { let ok = tap(byId("chat.group-settings"), wait: 5); settle(2); return ok }
        goBack(); settle(2); goBack(); settle(2)
        page("b09_mine") { openTab("nav_me") }
        page("b09_settings") { openTab("settings") }
        page("b09_settings_scrolled") { for _ in 0..<3 { app.swipeUp() }; settle(1); return true }
        page("b09_network_diagnostics") {
            guard tap(byId("settings-network-diagnostics")) else { return false }
            _ = byId("network-diagnostics-report").waitForExistence(timeout: 15)
            for _ in 0..<5 { app.swipeUp() }
            settle(2); return true
        }
        goBack(); settle(1)
    }


    // MARK: - 无障碍审计

    /// 对当前页面跑一次 performAccessibilityAudit，逐条记录（不让个别问题打断整套审计）。
    @available(iOS 17.0, *)
    private func audit(_ name: String) {
        final class Box: @unchecked Sendable { var lines: [String] = [] }
        let box = Box()
        do {
            try app.performAccessibilityAudit { @Sendable issue in
                let el = issue.element
                box.lines.append("type=\(issue.auditType.rawValue) | \(issue.compactDescription) | label=\(el?.label ?? "-") id=\(el?.identifier ?? "-") frame=\(el.map { "\($0.frame)" } ?? "-")")
                return true
            }
        } catch {
            box.lines.append("审计抛出错误: \(error)")
        }
        let lines = box.lines
        note("AUDIT[\(name)] 问题数=\(lines.count)")
        for l in lines { note("AUDIT[\(name)]   \(l)") }
        let path = outDir + "/audit_\(name).txt"
        try? (lines.joined(separator: "\n") + "\n").write(toFile: path, atomically: true, encoding: .utf8)
    }

    @available(iOS 17.0, *)
    func testC01_AccessibilityAudit() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        _ = byId("chat.home.list").waitForExistence(timeout: 10)
        audit("chat_list")
        _ = openPeerChat()
        audit("chat_detail")
        _ = tap(byId("chat-actions-more")); settle(2)
        audit("chat_info")
        goBack(); settle(1); goBack(); settle(1)
        _ = openTab("nav_contacts"); settle(1)
        audit("contacts")
        if openChatsPlusMenu() {
            audit("chats_plus_menu")
            dismissChatsPlusMenu()
        }
        _ = openTab("nav_me"); settle(1)
        audit("mine")
        _ = openTab("settings")
        audit("settings")
        if tap(byId("settings-network-diagnostics")) {
            _ = byId("network-diagnostics-report").waitForExistence(timeout: 10)
            settle(2)
            audit("network_diagnostics")
        }
        backToRoot()
    }

    @available(iOS 17.0, *)
    func testC02_AccessibilityAuditLogin() throws {
        try launchLoggedIn()
        if !app.buttons["auth.submit"].exists { performLogout() }
        _ = byId("auth.submit").waitForExistence(timeout: 10)
        audit("login")
    }

    private func performLogout() {
        _ = openTab("nav_me")
        _ = openTab("settings")
        let b = byId("logout")
        _ = scrollToFind(b)
        if tap(b) {
            let c = app.alerts.buttons[L("log_out")]
            if c.waitForExistence(timeout: 5) { c.tap() }
        }
        _ = byId("auth.submit").waitForExistence(timeout: 15)
    }

    // MARK: - i18n 中文扫描（逐页打开，收集含汉字的界面文本）
    //
    // 输出：
    //   REDCODE_I18N_SCAN_OUT   命中明细（TSV：页面 / 元素类型 / 字段 / identifier / 文本），默认 /tmp/ios-i18n-scan.txt
    //   REDCODE_I18N_PAGES_OUT  页面遍历日志（TSV：状态 / 页面 / 元素数 / 文本数 / 汉字命中数），默认 /tmp/ios-i18n-pages.txt
    // 汇总与“界面文案 / 数据”判定见 ios-app/scripts/i18n-scan-report.py。

    private var scanOut: String { ProcessInfo.processInfo.environment["REDCODE_I18N_SCAN_OUT"] ?? "/tmp/ios-i18n-scan.txt" }
    private var pagesOut: String { ProcessInfo.processInfo.environment["REDCODE_I18N_PAGES_OUT"] ?? "/tmp/ios-i18n-pages.txt" }

    private func hasHan(_ s: String) -> Bool {
        // 不用 \p{Han}：它按 Script_Extensions 匹配，会把 U+00B7 “·” 也算进去。
        s.unicodeScalars.contains { (0x3400...0x4DBF).contains($0.value) || (0x4E00...0x9FFF).contains($0.value) || (0xF900...0xFAFF).contains($0.value) }
    }

    private func appendLine(_ line: String, to path: String) {
        let data = Data((line + "\n").utf8)
        if let h = FileHandle(forWritingAtPath: path) {
            h.seekToEndOfFile(); h.write(data); try? h.close()
        } else {
            try? data.write(to: URL(fileURLWithPath: path))
        }
    }

    private struct ScanStats { var elements = 0; var texts = 0; var hits = 0 }

    /// 解析 debugDescription 的一行：`Type, 0x.., {{x, y}, {w, h}}, identifier: 'x', label: 'y', placeholderValue: 'p', value: v`。
    private func parseDescriptionLine(_ raw: String) -> (type: String, ident: String, fields: [(String, String)])? {
        let line = raw.trimmingCharacters(in: .whitespaces)
        let type = line.split(separator: ",", maxSplits: 1).first.map { String($0).trimmingCharacters(in: CharacterSet(charactersIn: "→ ")) } ?? "?"
        var ident = ""
        var fields: [(String, String)] = []
        for key in ["identifier", "label", "title", "placeholderValue", "value"] {
            guard let r = line.range(of: "\(key): ('([^']*)'|[^,]*)", options: .regularExpression) else { continue }
            var v = String(line[r]).dropFirst(key.count + 2).trimmingCharacters(in: .whitespaces)
            if v.hasPrefix("'"), v.hasSuffix("'"), v.count >= 2 { v = String(v.dropFirst().dropLast()) }
            if key == "identifier" { ident = v } else { fields.append((key, v)) }
        }
        return (type, ident, fields)
    }

    private func scanDescription(_ desc: String, page: String, seen: inout Set<String>, stats: inout ScanStats, lines: inout [String]) {
        // 多行 label（如协议正文）会跨行：把不以 “Type, 0x…” 开头的行并回上一条记录。
        var records: [String] = []
        for raw in desc.components(separatedBy: "\n") {
            let isStart = raw.range(of: "^\\s*[→↳]?\\s*[A-Za-z]+( \\([A-Za-z]+\\))?, 0x", options: .regularExpression) != nil
            if isStart || records.isEmpty { records.append(raw) } else { records[records.count - 1] += "\n" + raw }
        }
        var inKeyboard = false
        for line in records {
            if line.contains("Keyboard,") { inKeyboard = true }
            if inKeyboard { continue }
            if line.hasPrefix("Optional(Attributes") || line.hasPrefix("Attributes") || line.hasPrefix("Element subtree") { continue }
            guard let parsed = parseDescriptionLine(line) else { continue }
            stats.elements += 1
            for (field, text0) in parsed.fields where !text0.isEmpty {
                stats.texts += 1
                guard hasHan(text0) else { continue }
                let text = text0.replacingOccurrences(of: "\t", with: " ").replacingOccurrences(of: "\n", with: "\\n")
                let key = "\(parsed.type)|\(field)|\(text)"
                if seen.insert(key).inserted {
                    stats.hits += 1
                    lines.append([page, parsed.type, field, parsed.ident, text].joined(separator: "\t"))
                }
            }
        }
    }

    /// 扫描当前屏幕（应用层级 + 若有系统弹窗则含 SpringBoard），把含汉字的文本写入扫描文件。
    private func scan(_ page: String) {
        var seen = Set<String>(); var stats = ScanStats(); var lines: [String] = []
        scanDescription(app.debugDescription, page: page, seen: &seen, stats: &stats, lines: &lines)
        let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        if sb.alerts.count > 0 {
            scanDescription(sb.alerts.firstMatch.debugDescription, page: page + "[系统弹窗]", seen: &seen, stats: &stats, lines: &lines)
        }
        for l in lines { appendLine(l, to: scanOut) }
        appendLine(["OK", page, "\(stats.elements)", "\(stats.texts)", "\(stats.hits)"].joined(separator: "\t"), to: pagesOut)
        note("SCAN \(page): 元素=\(stats.elements) 文本=\(stats.texts) 汉字命中=\(stats.hits)")
    }

    private func scanMissed(_ page: String, reason: String = "") {
        appendLine(["UNREACHED", page, "0", "0", "0", reason].joined(separator: "\t"), to: pagesOut)
        note("SCAN 未到达 \(page) \(reason)")
    }

    /// 打开一个页面并扫描：nav 返回 false 视为未到达（仍截图留证）。
    @discardableResult
    private func visit(_ name: String, wait: UInt32 = 2, _ nav: () -> Bool) -> Bool {
        let ok = nav()
        settle(wait)
        if ok { scan(name) } else { scanMissed(name) }
        shot("i18n_" + name + (ok ? "" : "_UNREACHED"))
        return ok
    }

    /// 当前页滚动到底，每滚一屏扫描一次（覆盖长页面下半部分）。
    private func scanScrolling(_ name: String, screens: Int = 3) {
        for i in 1...screens {
            app.swipeUp(); settle(1)
            scan("\(name)#滚动\(i)")
        }
        for _ in 0..<screens { app.swipeDown() }
        settle(1)
    }

    /// 关闭可能残留的弹窗 / 面板（取消、关闭）。
    private func dismissTransient() {
        for key in ["chat_cancel", "cancel", "close", "group_back"] {
            let b = app.alerts.buttons[L(key)]
            if b.exists, b.isHittable { b.tap(); settle(1); return }
        }
        let sheetCancel = app.sheets.buttons[L("chat_cancel")]
        if sheetCancel.exists, sheetCancel.isHittable { sheetCancel.tap(); settle(1) }
    }

    private func typeInto(_ el: XCUIElement, _ text: String) {
        guard el.waitForExistence(timeout: 5) else { return }
        focus(el)
        el.typeText(text)
    }

    /// 点击输入框并确认拿到键盘焦点（键盘已弹出时再点另一个框，焦点偶尔不转移）。
    private func focus(_ el: XCUIElement) {
        for attempt in 0..<3 {
            if attempt == 2 { el.coordinate(withNormalizedOffset: CGVector(dx: 0.3, dy: 0.5)).tap() } else { el.tap() }
            sleep(1)
            let q = app.descendants(matching: .any).matching(NSPredicate(format: "hasKeyboardFocus == 1"))
            if q.count > 0 { return }
        }
    }

    /// 当前可点的文本输入框（搜索框优先），避免命中隐藏 Tab 根页里的同类输入框。
    private func visibleInput() -> XCUIElement {
        let q = app.searchFields.allElementsBoundByIndex + app.textFields.allElementsBoundByIndex
        return q.first(where: { $0.exists && $0.isHittable }) ?? app.searchFields.firstMatch
    }

    private func hideKeyboard() {
        if app.keyboards.count > 0 { app.typeText("\n") }
        settle(1)
    }

    private func scrollToTop() {
        for _ in 0..<5 { app.swipeDown() }
        settle(1)
    }

    /// 关闭系统相册选择器（PHPicker，取消按钮的 identifier 恒为 Cancel）；关不掉就下滑收起。
    private func closePhotoPicker() {
        let cancel = app.buttons["Cancel"]
        if cancel.waitForExistence(timeout: 2), cancel.isHittable { cancel.tap() } else if app.otherElements["PXGGridLayout-Group"].exists { app.swipeDown() }
        settle(1)
    }

    /// 关闭登录页弹出的协议页（页内左上角返回按钮；找不到就下滑收起）。
    private func closeLegalSheet() {
        if backButton().exists { goBack() } else { app.swipeDown() }
        settle(1)
        if byId("legal-document-screen").exists { app.swipeDown(velocity: .fast); settle(1) }
    }

    private func closeSheetIfAny() {
        if app.buttons[L("close")].exists, app.buttons[L("close")].isHittable { app.buttons[L("close")].firstMatch.tap(); settle(1) }
    }

    // MARK: D01 四个 Tab 根页与二级页

    func testD01_TabsAndPrimaryPages() throws {
        try launchLoggedIn()
        visit("D01 会话列表") { openTab("nav_chats") && byId("chat.home.list").waitForExistence(timeout: 15) }
        visit("D01 全局搜索-初始") { tap(byId("chat-search")) }
        typeInto(app.searchFields.firstMatch, "zzzqq\n")
        settle(3)
        scan("D01 全局搜索-无结果/空状态"); shot("i18n_global_search_empty")
        backToRootViaCancel()
        visit("D01 我的收藏(会话列表入口)") { tap(any(L("chat_favorite_chat"))) }
        backToRoot()

        visit("D01 联系人") { openTab("nav_contacts") }
        scanScrolling("D01 联系人", screens: 1)
        visit("D01 新的朋友") { tap(byId("contacts.new-friends")) }
        _ = tap(byId("friend-request-tab-outgoing"), wait: 2); settle(1); scan("D01 新的朋友-我发出的")
        backToRoot(); _ = openTab("nav_contacts")
        visit("D01 群组目录") { tap(byId("contacts.group-directory")) }
        backToRoot(); _ = openTab("nav_contacts")
        visit("D01 联系人-更多菜单") { tap(byId("contacts.more")) }
        visit("D01 添加好友") { tapTop(L("contacts_add_friend")) }
        let search = app.textFields["add-friend.search"].exists ? app.textFields["add-friend.search"] : app.searchFields.firstMatch
        typeInto(search, "zzzqq_no_such_user\n")
        hideKeyboard()
        settle(3); scan("D01 添加好友-无结果/错误"); shot("i18n_add_friend_empty")
        backToRoot(); _ = openTab("nav_contacts")
        visit("D01 创建群组") {
            var ok = tap(byId("contacts.create-group"), wait: 2)
            if !ok, tap(byId("contacts.more")) { ok = tap(any(L("create_group"))) }
            return ok
        }
        backToRoot()

        visit("D01 聊天页新建菜单") { openChatsPlusMenu() }
        visit("D01 扫一扫") {
            let ok = tap(byId("chats-plus-scan")); settle(2)
            let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            if sb.alerts.count > 0 { scan("D01 扫一扫-相机权限系统弹窗"); shot("i18n_camera_permission"); sb.alerts.buttons.element(boundBy: 0).tap() }
            return ok
        }
        backToRoot()

        visit("D01 我的") { openTab("nav_me") }
        scanScrolling("D01 我的", screens: 1)
        visit("D01 个人资料") { tap(byId("mine-profile")) }
        backToRoot(); _ = openTab("nav_me")
        visit("D01 我的二维码(我的)") { tap(byId("mine-my-qr-code")) }
        backToRoot(); _ = openTab("nav_me")
        visit("D01 我的收藏") { mineRow("my_favorites") }
        backToRoot(); _ = openTab("nav_me")
        visit("D01 用户协议") { mineRow("legal_user_agreement_title") }
        scanScrolling("D01 用户协议", screens: 2)
        backToRoot(); _ = openTab("nav_me")
        visit("D01 隐私政策") { mineRow("legal_privacy_policy_title") }
        scanScrolling("D01 隐私政策", screens: 2)
        backToRoot()
    }

    // MARK: D02 设置全部子页 / 账号与安全

    func testD02_SettingsAndAccount() throws {
        try launchLoggedIn()
        _ = openTab("nav_me")
        visit("D02 账号与安全") { mineRow("account_security") }
        scanScrolling("D02 账号与安全", screens: 1)
        // 每个子页都从“我的”根页重新进入，避免返回层级错位。
        let accountSubs: [(String, String)] = [
            ("login_devices", "D02 登录设备"), ("login_history", "D02 登录记录"),
            ("encryption_devices", "D02 加密设备"), ("change_password", "D02 修改密码"),
            ("blocked_users", "D02 黑名单"), ("deactivate_account", "D02 注销账号(只看不提交)"),
        ]
        for (key, name) in accountSubs {
            backToRoot(); _ = openTab("nav_me"); _ = mineRow("account_security")
            if key == "encryption_devices", !any(L(key)).exists {
                scanMissed(name, reason: "账号安全页没有该入口（E2EE 未启用）")
                continue
            }
            visit(name) { mineRow(key) }
            if key == "change_password" {
                // 本地校验错误（两次新密码不一致，不发请求）
                let fields = app.secureTextFields.allElementsBoundByIndex.filter { $0.exists && $0.isHittable }
                if fields.count >= 3 {
                    for (idx, v) in ["Aa123456", "Bb123456", "Cc123456"].enumerated() { typeInto(fields[idx], v) }
                    hideKeyboard()
                    _ = tap(byId("password-submit"), wait: 2); settle(2)
                    scan("D02 修改密码-本地校验错误"); shot("i18n_password_mismatch")
                }
            }
        }
        backToRoot()

        _ = openTab("nav_me")
        visit("D02 设置") { openTab("settings") }
        scanScrolling("D02 设置", screens: 3)
        visit("D02 设置-聊天") { mineRow("chat") }
        scanScrolling("D02 设置-聊天", screens: 1)
        goBackKeep()
        visit("D02 设置-我的表情") { mineRow("my_stickers") }
        _ = tap(byId("my-stickers-store"), wait: 2); settle(2); scan("D02 表情商店")
        goBackKeep(); goBackKeep()
        visit("D02 版本信息") { mineRow("version_information") }
        scanScrolling("D02 版本信息", screens: 2)
        goBackKeep()
        // 网络诊断与意见反馈在设置页下方
        for _ in 0..<3 { app.swipeUp() }
        visit("D02 网络诊断") {
            let ok = tap(byId("settings-network-diagnostics"))
            _ = byId("network-diagnostics-report").waitForExistence(timeout: 15)
            return ok
        }
        scanScrolling("D02 网络诊断", screens: 3)
        goBackKeep()
        visit("D02 意见反馈") { mineRow("feedback") }
        _ = tap(byId("feedback-submit"), wait: 2); settle(2)
        scan("D02 意见反馈-空提交校验"); shot("i18n_feedback_empty_submit")
        backToRoot()
    }

    // MARK: D03 私聊详情 / 面板 / 长按菜单 / 转发 / 翻译 / 聊天信息

    func testD03_PeerChat() throws {
        try launchLoggedIn()
        visit("D03 私聊详情") { openPeerChat() }
        visit("D03 + 号面板") { tap(byId("composer-more")) }
        visit("D03 + 号面板-相册(系统选择器)") {
            let ok = tap(any(L("chat_composer_photo"), exact: true), wait: 3); settle(2)
            let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
            if sb.alerts.count > 0 { scan("D03 相册权限系统弹窗"); sb.alerts.buttons.element(boundBy: 0).tap(); settle(1) }
            return ok
        }
        closePhotoPicker()
        visit("D03 表情面板") { tap(byId("emoji-toggle")) }
        visit("D03 语音模式") { tap(byId("composer-voice")) }
        _ = tap(byId("composer-voice"), wait: 2)

        // 消息操作入口：长按最靠下的、可点的消息文本 -> 快捷菜单 -> “消息操作”完整面板。
        var hasMsg = false
        func openActionSheet() -> Bool {
            let texts = app.staticTexts.allElementsBoundByIndex.filter {
                $0.exists && $0.isHittable && $0.label.count >= 4 && $0.frame.minY > 170 && $0.frame.maxY < 740
                    && !$0.label.contains(":") // 排除时间戳
            }
            guard let msg = texts.max(by: { $0.frame.minY < $1.frame.minY }) else { return false }
            msg.press(forDuration: 1.2); settle(1)
            if !byId("message-action-sheet").exists { _ = tap(any(L("chat_message_actions"), exact: true), wait: 3) }
            return byId("message-action-sheet").waitForExistence(timeout: 4)
        }
        visit("D03 消息操作入口") { hasMsg = openActionSheet(); return hasMsg }
        if hasMsg {
            let ids = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-action-'")).allElementsBoundByIndex.map { "\($0.identifier)=\($0.label)" }
            note("消息操作项: \(ids)")
            // 依次打开 转发 / 已读情况 / 翻译（只看页面，不确认发送）。
            for (key, name) in [("chat_forward", "D03 转发"), ("chat_read_details", "D03 已读情况"), ("chat_translation_action", "D03 翻译(语言对/披露)")] {
                if !byId("message-action-sheet").exists, !openActionSheet() { break }
                let item = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-action-' AND label CONTAINS %@", L(key))).firstMatch
                guard item.exists else { scanMissed(name, reason: "操作面板没有该项"); continue }
                visit(name) { tap(item, wait: 3) }
                dismissTransient()
                if !byId("chat.composer.input").exists { goBack(); settle(1) }
                if app.buttons[L("chat_cancel")].exists { app.buttons[L("chat_cancel")].firstMatch.tap(); settle(1) }
            }
        }
        // 聊天信息页及其子页
        if !byId("chat-settings-open").exists { _ = tap(byId("chat-actions-more")); settle(2) }
        visit("D03 聊天信息") { byId("chat-settings-open").waitForExistence(timeout: 5) }
        scanScrolling("D03 聊天信息", screens: 1)
        visit("D03 聊天设置") { tap(byId("chat-settings-open"), wait: 4) }
        goBackKeep()
        visit("D03 搜索聊天记录") { tap(byId("chat-search-open"), wait: 4) }
        typeInto(visibleInput(), "zzzqq\n")
        settle(3); scan("D03 搜索聊天记录-无结果"); shot("i18n_chat_search_empty")
        goBackKeep()
        visit("D03 聊天信息-对方资料") { tap(byId("chat-info-profile"), wait: 3) }
        backToRoot()
    }

    // MARK: D04 群聊详情 / 群设置 / 群管理子页

    /// 进入 Grupo QA 的群设置页（每个子页前都重新进入，避免返回层级错位）。
    private func openGroupSettings() -> Bool {
        backToRoot()
        _ = openTab("nav_chats")
        for _ in 0..<2 {
            if let row = chatRow(containing: "Grupo QA") {
                row.tap(); settle(3)
                if byId("chat.composer.input").waitForExistence(timeout: 10), tap(byId("chat.group-settings"), wait: 5) { return true }
            }
            backToRoot(); _ = openTab("nav_chats")
        }
        return false
    }

    func testD04_Group() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        visit("D04 群聊详情") {
            guard let row = chatRow(containing: "Grupo QA") else { return false }
            row.tap(); settle(3)
            return byId("chat.composer.input").waitForExistence(timeout: 10)
        }
        visit("D04 群聊+号面板") { tap(byId("composer-more")) }
        visit("D04 群投票创建") { tap(byId("create-poll"), wait: 3) || tap(any(L("chat_composer_poll")), wait: 3) }
        dismissTransient(); closeSheetIfAny()
        visit("D04 群设置") { tap(byId("chat.group-settings"), wait: 5) }
        scanScrolling("D04 群设置", screens: 4)
        // 子页：每个都重新进入群设置再 push。
        let subpages: [(String, String)] = [
            ("group_admins", "D04 群管理员"), ("group_join_requests", "D04 入群申请"),
            ("group_invite_members", "D04 邀请成员"), ("group_rules", "D04 群规则"),
            ("group_mute_management", "D04 禁言管理"), ("group_operation_logs", "D04 操作日志"),
            ("group_announcement", "D04 群公告"), ("group_name", "D04 群名称"),
            ("group_description", "D04 群简介"), ("contacts_report_group_entry", "D04 举报群"),
            ("group_add", "D04 添加成员(宫格+)"), ("group_remove", "D04 移除成员(宫格-)"),
        ]
        for (key, name) in subpages {
            guard openGroupSettings() else { scanMissed(name, reason: "无法进入群设置"); continue }
            scrollToTop()
            if key == "group_add" || key == "group_remove" {
                visit(name) { tap(any(L(key), exact: true), wait: 3) }
            } else {
                visit(name) { mineRow(key) }
            }
        }
        backToRoot()
    }

    /// 群设置里的弹窗 / 面板类入口：只打开，不确认。
    func testD04b_GroupDialogs() throws {
        try launchLoggedIn()
        let dialogs: [(String, String)] = [
            ("group_update_avatar", "D04 群头像选择"), ("chat_clear_history", "D04 清空聊天记录确认"),
            ("group_leave_chat", "D04 退出群聊确认"), ("group_dissolve", "D04 解散群聊"),
        ]
        for (key, name) in dialogs {
            guard openGroupSettings() else { scanMissed(name, reason: "无法进入群设置"); continue }
            scrollToTop()
            visit(name) { mineRow(key) }
            dismissTransient(); closeSheetIfAny()
            if app.buttons[L("cancel")].exists { app.buttons[L("cancel")].firstMatch.tap(); settle(1) }
        }
        backToRoot()
    }

    // MARK: D05 联网失败的错误状态（把 API 指向不可达地址启动）

    func testD05_OfflineStates() throws {
        _ = try credentials()
        app.launchArguments = []
        app.launchEnvironment["REDCODE_API_BASE_URL"] = "http://127.0.0.1:1"
        app.launchEnvironment["REDCODE_WS_URL"] = "ws://127.0.0.1:1/ws"
        app.launch(); sleep(4); app.tap()
        visit("D05 离线-会话列表") { openTab("nav_chats") }
        visit("D05 离线-联系人") { openTab("nav_contacts") }
        visit("D05 离线-新的朋友") { tap(byId("contacts.new-friends")) }
        backToRoot()
        _ = openTab("nav_me")
        visit("D05 离线-登录设备") { mineRow("account_security") && mineRow("login_devices") }
        goBackKeep()
        visit("D05 离线-登录记录") { mineRow("login_history") }
        goBackKeep()
        visit("D05 离线-黑名单") { mineRow("blocked_users") }
        backToRoot()
        _ = openTab("nav_me")
        visit("D05 离线-版本信息") { openTab("settings") && mineRow("version_information") }
        goBackKeep()
        visit("D05 离线-意见反馈提交") {
            guard mineRow("feedback") else { return false }
            typeInto(byId("feedback-content"), "i18n probe")
            hideKeyboard()
            _ = tap(byId("feedback-submit"), wait: 2); settle(3)
            return true
        }
        backToRoot()
        visit("D05 离线-私聊详情") { openPeerChat() }
        backToRoot()
    }

    // MARK: D06 登录 / 注册 / 找回密码 / 协议 / 错误（最后执行，会先退出登录再重新登录）

    func testD06_AuthPages() throws {
        _ = try credentials()
        reloginInTeardown = true
        try launchLoggedIn()
        if !app.buttons["auth.submit"].exists { performLogout() }
        visit("D06 登录页") { byId("auth.submit").waitForExistence(timeout: 15) }
        scanScrolling("D06 登录页", screens: 1)
        visit("D06 登录-空提交错误") {
            _ = tap(byId("auth.submit"), wait: 3); settle(1)
            return true
        }
        visit("D06 协议提示弹窗(未勾选提交)") {
            typeInto(app.textFields["auth.account.input"], "zzzqq_no_such_user")
            hideKeyboard()
            typePassword(app.secureTextFields["auth.password.input"], "Wrong12345")
            hideKeyboard()
            _ = tap(byId("auth.submit"), wait: 3); settle(2)
            return true
        }
        if byId("auth.terms-prompt.confirm").exists { tap(byId("auth.terms-prompt.confirm")); settle(3) }
        visit("D06 登录-账号不存在/密码错误(服务端错误)") {
            _ = tap(byId("auth.submit"), wait: 3); settle(4)
            return true
        }
        visit("D06 用户协议(登录页链接)") { tap(any(L("user_agreement"), exact: true), wait: 3) }
        scanScrolling("D06 用户协议(登录页)", screens: 1)
        closeLegalSheet()
        visit("D06 隐私政策(登录页链接)") { tap(any(L("privacy_policy"), exact: true), wait: 3) }
        closeLegalSheet()
        visit("D06 忘记密码") { tap(byId("auth.forgot-password"), wait: 3) }
        if byId("auth.reset.help").exists {
            visit("D06 忘记密码-查看帮助") { tap(byId("auth.reset.help"), wait: 2) }
        }
        if byId("auth.reset.back").exists { tap(byId("auth.reset.back")); settle(1) }
        visit("D06 注册页") { tap(byId("auth.toggle-mode"), wait: 3) }
        scanScrolling("D06 注册页", screens: 1)
        // 不在注册页提交真实数据（会创建账号）：只清空后提交，触发本地校验提示。
        visit("D06 注册-空表单提交(本地校验)") {
            let toggle = byId("auth.terms.toggle")
            if "\(toggle.value ?? "")" != "1" { toggle.tap(); settle(1) }
            _ = tap(byId("auth.submit"), wait: 3); settle(2)
            return true
        }
        if byId("auth.toggle-mode").exists { tap(byId("auth.toggle-mode")); settle(1) }
        visit("D06 登录页-网络诊断") { tap(byId("auth.network-diagnostics"), wait: 3) }
        _ = byId("network-diagnostics-report").waitForExistence(timeout: 15)
        scanScrolling("D06 登录页-网络诊断", screens: 3)
        // 登录态由 tearDown 恢复（见 reloginInTeardown）。
    }

    func testZ99_Logout() throws {
        try launchLoggedIn()
        _ = openTab("nav_me")
        _ = openTab("settings")
        page("logout_confirm_dialog") {
            let b = byId("logout")
            _ = scrollToFind(b)
            return tap(b)
        }
        page("logged_out_login_page") {
            let c = app.alerts.buttons[L("log_out")]
            guard c.waitForExistence(timeout: 5) else { return false }
            c.tap()
            let back = byId("auth.submit").waitForExistence(timeout: 15)
            note("退出后是否有错误提示 auth.error: \(app.descendants(matching: .any)["auth.error"].exists)")
            return back && !app.descendants(matching: .any)["auth.error"].exists
        }
    }


    // MARK: - L 组：诊断日志（011 T041）

    /// 设置 → 关于 → 诊断日志：截图入口与页面，调天数，导出后截系统分享面板（不选择任何分享目标，直接关闭）。
    func testL01_DiagnosticLogsExport() throws {
        try launchLoggedIn()
        _ = openTab("settings")
        page("l01_settings_about_entry") {
            let r = byId("settings-about")
            let ok = scrollToFind(r); settle(1); return ok
        }
        page("l01_about_diagnostic_logs_row") {
            guard tap(byId("settings-about")) else { return false }
            _ = byId("version-screen").waitForExistence(timeout: 10)
            // 关于页外层的 version-screen 标识覆盖了行标识，按文案定位。
            let row = any(L("diagnostic_logs"), exact: true)
            let ok = scrollToFind(row); settle(1); return ok
        }
        page("l01_diagnostic_logs_page") {
            guard tap(any(L("diagnostic_logs"), exact: true)) else { return false }
            let ok = byId("diagnostic-logs-export").waitForExistence(timeout: 10)
            note("诊断日志默认天数: \(byId("diagnostic-logs-days-value").label)")
            return ok
        }
        page("l01_diagnostic_logs_days_8") {
            let stepper = app.steppers["diagnostic-logs-days"]
            guard stepper.waitForExistence(timeout: 5) else { return false }
            stepper.buttons.element(boundBy: 1).tap(); settle(1)
            note("加一天后: \(byId("diagnostic-logs-days-value").label)")
            return true
        }
        page("l01_share_sheet") {
            guard tap(byId("diagnostic-logs-export")) else { return false }
            let sheet = app.otherElements["ActivityListView"]
            let ok = sheet.waitForExistence(timeout: 20) || app.navigationBars["UIActivityContentView"].waitForExistence(timeout: 5)
            settle(2)
            return ok
        }
        // 关闭分享面板（不分享）。
        let close = app.buttons["header.closeButton"]
        if close.exists { close.tap() } else { app.swipeDown() }
        settle(1)
        backToRoot()
    }

    // MARK: - E 组：附件上传体验验收（Grupo QA）

    /// 通过 Debug 环境变量 REDCODE_UITEST_ATTACH 预置待发送附件（见 ChatDetailView.applyUITestAttachments），其余全部走真实 UI/后端。
    private func openGrupoQA() -> Bool {
        _ = openTab("nav_chats")
        let rows = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.'"))
        _ = rows.firstMatch.waitForExistence(timeout: 10)
        guard let row = rows.allElementsBoundByIndex.first(where: { $0.label.contains("Grupo QA") }) else {
            note("会话列表中没有 Grupo QA：\(rows.allElementsBoundByIndex.map { $0.label })")
            return false
        }
        row.tap(); settle(3)
        return byId("chat.composer.input").waitForExistence(timeout: 10)
    }

    private func uploadPercentLabels() -> [String] {
        app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS '%' AND (label CONTAINS 'MB' OR label CONTAINS 'KB' OR label BEGINSWITH 'Subiendo')"))
            .allElementsBoundByIndex.prefix(4).map { $0.label }
    }

    /// 发送一个预置附件，沿途截图：待发送条 → 上传中气泡（多次，含百分比与已传/总大小）→ 完成态；返回是否看到完成。
    @discardableResult
    private func runUploadScenario(
        _ tag: String, path: String, original: Bool = false, cancelAfterSeconds: Double? = nil,
        maxSeconds: Int = 120, recallAfter: Bool = true
    ) -> Bool {
        app.terminate()
        app.launchEnvironment["REDCODE_UITEST_ATTACH"] = path
        app.launch(); sleep(3)
        app.tap()
        var ready = false
        page("\(tag)_01_chat") { ready = openGrupoQA(); return ready }
        guard ready else { return false }
        settle(3)
        page("\(tag)_02_pending_strip") { byId("chat.composer.send").waitForExistence(timeout: 15) }
        if original {
            page("\(tag)_03_original_toggle") {
                let toggle = byId("composer-send-original-toggle")
                guard toggle.waitForExistence(timeout: 8) else { return false }
                toggle.tap(); settle(2); return true
            }
        }
        let started = Date()
        guard tap(byId("chat.composer.send")) else { note("\(tag): 找不到发送按钮"); return false }
        // 立即截图：本地气泡应在点击发送后马上出现（不等网络）。
        usleep(400_000)
        shot("\(tag)_04_bubble_immediately")
        let cancel = app.buttons["attachment.upload.cancel"]
        var shots = 0
        var sawProgress = false
        var cancelled = false
        for tick in 0..<(maxSeconds * 2) {
            if cancel.exists {
                sawProgress = true
                if shots < 5 && tick % 3 == 0 {
                    shots += 1
                    shot("\(tag)_05_uploading_\(shots)")
                    note("\(tag) 进度文案: \(uploadPercentLabels())")
                }
                if let after = cancelAfterSeconds, !cancelled, Date().timeIntervalSince(started) >= after {
                    cancel.tap(); cancelled = true
                    settle(2)
                    shot("\(tag)_06_after_cancel")
                    return handleCancelledUpload(tag)
                }
            } else if sawProgress {
                break // 取消按钮消失 = 上传阶段结束
            } else if tick > 16, app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-delivered-' OR identifier BEGINSWITH 'message-reads-'")).count > 0 {
                break // 上传很快，已送达
            }
            usleep(500_000)
        }
        let elapsed = Date().timeIntervalSince(started)
        note("\(tag): 看到上传进度=\(sawProgress)，耗时 \(String(format: "%.1f", elapsed))s")
        settle(3)
        shot("\(tag)_07_done")
        let stillSending = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'message-sending-'")).count
        let failed = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'resend-message-'")).count
        note("\(tag): 仍在发送=\(stillSending) 失败重试按钮=\(failed)")
        if recallAfter { recallLatestOwnMessage(tag) }
        return stillSending == 0 && failed == 0
    }

    private func handleCancelledUpload(_ tag: String) -> Bool {
        // 取消后消息保留为失败态，可重试（重试会重新上传到完成）。
        let retry = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'resend-message-' OR identifier == 'attachment.upload.retry'")).firstMatch
        let shown = retry.waitForExistence(timeout: 8)
        note("\(tag): 取消后可见重试入口=\(shown)")
        guard shown else { return false }
        retry.tap()
        for _ in 0..<240 {
            if app.buttons["attachment.upload.cancel"].exists { break }
            usleep(500_000)
        }
        shot("\(tag)_07_retry_uploading")
        for _ in 0..<240 {
            if !app.buttons["attachment.upload.cancel"].exists { break }
            usleep(500_000)
        }
        settle(3)
        shot("\(tag)_08_retry_done")
        let failed = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'resend-message-'")).count
        recallLatestOwnMessage(tag)
        return failed == 0
    }

    /// 撤回/删除刚发出的测试消息（Grupo QA 里不留测试残留）。
    private func recallLatestOwnMessage(_ tag: String) {
        let more = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'message-actions-'")).allElementsBoundByIndex
            .filter { $0.exists && $0.isHittable }.max(by: { $0.frame.minY < $1.frame.minY })
        guard let more else { note("\(tag): 没找到消息操作入口，未撤回"); return }
        more.tap(); settle(1)
        let recall = app.buttons["message-action-recall"]
        if recall.waitForExistence(timeout: 4) {
            recall.tap(); settle(1)
            let confirm = app.alerts.buttons[L("chat_recall_message")]
            if confirm.waitForExistence(timeout: 3) { confirm.tap() }
            settle(2)
            shot("\(tag)_09_recalled")
            note("\(tag): 已撤回测试消息")
        } else {
            note("\(tag): 菜单无撤回项，改为关闭菜单")
            app.swipeDown()
        }
    }

    func testE01_UploadBubbles() throws {
        _ = try credentials()
        let base = ProcessInfo.processInfo.environment["REDCODE_ACC_MEDIA"] ?? "/tmp/ios-upload-acc"
        var results: [String: Bool] = [:]
        if ProcessInfo.processInfo.environment["REDCODE_ACC_ONLY"] == "cancel" {
            results["file_60mb_cancel_retry"] = runUploadScenario("e01f_cancel_retry", path: base + "/acc-upload-60mb.zip", cancelAfterSeconds: 3)
            note("E01 汇总: \(results)")
            XCTAssertTrue(results.values.allSatisfy { $0 }, "取消/重试场景失败：\(results)")
            return
        }
        results["image_compressed"] = runUploadScenario("e01a_image", path: base + "/photo-large.jpg")
        results["image_original_multipart"] = runUploadScenario("e01b_image_original", path: base + "/photo-large.jpg", original: true)
        results["video"] = runUploadScenario("e01c_video", path: base + "/sample-video.mp4")
        results["file_3mb_single_put"] = runUploadScenario("e01d_file3mb", path: base + "/acc-upload-3mb.pdf")
        results["file_60mb_multipart"] = runUploadScenario("e01e_file60mb", path: base + "/acc-upload-60mb.zip")
        results["file_60mb_cancel_retry"] = runUploadScenario("e01f_cancel_retry", path: base + "/acc-upload-60mb.zip", cancelAfterSeconds: 3)
        note("E01 汇总: \(results.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }.joined(separator: ", "))")
        XCTAssertTrue(results.values.allSatisfy { $0 }, "上传验收场景存在失败：\(results)")
    }
}

// MARK: - 019 消息与隐私补齐（本机 API，测试账号 ios019a 开通 zh_customer、对端 ios019b）

extension RedCodeIMAcceptanceUITests {
    private var peer: String { ProcessInfo.processInfo.environment["REDCODE_ACC_PEER"] ?? "ios019b" }

    private func open019Chat() -> Bool {
        _ = openTab("nav_chats")
        guard let row = chatRow(containing: peer) else { return false }
        row.tap(); settle(3)
        return byId("chat.composer.input").waitForExistence(timeout: 10)
    }

    private func message(containing text: String) -> XCUIElement {
        let q = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'chat.message.' AND label CONTAINS %@", text))
        return resolve(q)
    }

    private func tapIdOrLabel(_ id: String, _ key: String) -> Bool {
        let el = byId(id)
        if el.exists, el.isHittable { el.tap(); return true }
        let label = any(L(key), exact: true)
        _ = scrollToFind(label)
        return tap(label, wait: 4)
    }

    private func dismissOverlay() {
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.12)).tap()
        settle(1)
    }

    /// 019 验收登录：填写账号密码 → 登录 → 协议弹窗点“同意并继续”（不勾选协议框，走弹窗同意）。
    func test019_0_Login() throws {
        let (user, pass) = try credentials()
        app.launch(); settle(3)
        if tabBarVisible() { note("019 已登录"); return }
        let acc = app.textFields["auth.account.input"]
        guard acc.waitForExistence(timeout: 15) else { shot("019_login_UNREACHED"); return }
        acc.tap(); clearField(acc); acc.typeText(user)
        let pw = app.secureTextFields["auth.password.input"]
        guard pw.waitForExistence(timeout: 5) else { return }
        typePassword(pw, pass)
        let goKey = app.keyboards.buttons["Go"]
        if goKey.exists, goKey.isHittable { goKey.tap() } else { _ = tap(byId("auth.submit")) }
        settle(2)
        let agree = app.buttons[L("v4_auth_agree_continue")]
        if agree.waitForExistence(timeout: 5) {
            agree.tap()
        } else if byId("auth.terms-prompt.agree").exists {
            _ = tap(byId("auth.terms-prompt.agree"))
        }
        dump("019_login_after_agree")
        let sb = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for name in ["Allow", "允许", "Permitir"] {
            let b = sb.alerts.buttons[name]
            if b.waitForExistence(timeout: 4) { b.tap(); break }
        }
        dismissSystemDialogs()
        page("019_login_chat_list") { any(L("nav_chats"), exact: true).waitForExistence(timeout: 25) }
    }

    /// 011 T048 L3：群主在临时群“QA T048 temporal”里经“添加成员”拉入好友 B（`members/add`），应直接入群并提示“已加入”。
    /// 群名与 B 的用户名经 `REDCODE_T048_GROUP` / `REDCODE_T048_PEER` 传入；缺失则跳过。
    func testT048_AddMemberJoined() throws {
        let env = ProcessInfo.processInfo.environment
        guard let group = env["REDCODE_T048_GROUP"], let peer = env["REDCODE_T048_PEER"] else {
            throw XCTSkip("缺少 REDCODE_T048_GROUP / REDCODE_T048_PEER")
        }
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("t048_group_chat") {
            // 列表若停在编辑（多选）模式，先点“完成”退出，否则点行只会勾选。
            let done = app.buttons[L("v4_chats_done")]
            if done.exists, done.isHittable { done.tap(); settle(1) }
            guard let row = chatRow(containing: group) else { return false }
            row.tap(); settle(3)
            return byId("chat.group-settings").waitForExistence(timeout: 10)
        }
        page("t048_group_profile") { tap(byId("chat.group-settings")) && byId("v4-group-quick-add").waitForExistence(timeout: 10) }
        page("t048_add_members_page") {
            guard tap(byId("v4-group-quick-add")) else { return false }
            settle(3)
            return byId("v4-groups-pick-submit").waitForExistence(timeout: 8)
        }
        note("添加按钮: \(byId("v4-groups-pick-submit").label)")
        page("t048_peer_selected") {
            let row = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", peer)).firstMatch
            guard tap(row) else { return false }
            settle(1)
            return byId("v4-groups-pick-submit").isEnabled
        }
        note("添加按钮（已选）: \(byId("v4-groups-pick-submit").label)")
        let joined = L("v4_group_add_joined").replacingOccurrences(of: "%@", with: "")
            .trimmingCharacters(in: .whitespaces)
        page("t048_add_joined_toast") {
            guard tap(byId("v4-groups-pick-submit")) else { return false }
            let toast = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", joined)).firstMatch
            let ok = toast.waitForExistence(timeout: 10)
            note("提示: \(ok ? toast.label : "未出现")")
            return ok
        }
    }

    func test019_A_ChatMenusAndRetained() throws {
        try launchLoggedIn()
        page("019_chat_retained_original") { open019Chat() && message(containing: "retirar").waitForExistence(timeout: 8) }
        page("019_own_message_menu_recall_delete") {
            let own = message(containing: "Mensaje propio")
            guard own.waitForExistence(timeout: 5) else { return false }
            own.press(forDuration: 1.0); settle(1)
            note("菜单: \(buttonLabels())")
            return byId("message-action-recall").exists && byId("message-action-delete").exists
        }
        page("019_delete_confirm_also_for_peer") {
            guard tap(byId("message-action-delete")) else { return false }
            settle(1)
            return byId("confirm-checkbox").waitForExistence(timeout: 4)
        }
        _ = tap(byId("confirm-cancel"), wait: 3); settle(1)
        page("019_retained_menu_copy_translate_delete") {
            let retained = message(containing: "retirar")
            guard retained.waitForExistence(timeout: 5) else { return false }
            retained.press(forDuration: 1.0); settle(1)
            note("保留原文菜单: \(buttonLabels())")
            return byId("message-action-copy").exists && !byId("message-action-forward").exists
        }
        dismissOverlay()
        page("019_multiselect_recall_delete") {
            let own = message(containing: "Mensaje propio")
            own.press(forDuration: 1.0); settle(1)
            guard tap(byId("message-action-select")) else { return false }
            settle(1)
            return byId("chat.select.recall").exists && byId("chat.select.delete").exists
        }
        _ = tap(byId("chat.select.cancel"), wait: 3); settle(1)
    }

    func test019_B_ChatInfoMuteMediaBio() throws {
        try launchLoggedIn()
        guard open019Chat() else { return }
        page("019_chat_info_bio_translate_media") { let ok = tap(byId("chat-actions-more")); settle(3); return ok && byId("chat-info-media-tabs").waitForExistence(timeout: 6) }
        page("019_chat_info_links_tab") {
            app.swipeUp(); settle(1)
            let ok = tapTop(L("v4_media_tab_link")); settle(3)
            return ok
        }
        app.swipeDown(); settle(1)
        page("019_mute_duration_sheet") {
            let ok = tap(app.switches["chat-info-muted-toggle"].firstMatch, wait: 4); settle(1)
            return ok && any(L("v4_mute_8h"), exact: true).waitForExistence(timeout: 4)
        }
        page("019_muted_until") {
            let ok = tap(any(L("v4_mute_8h"), exact: true)); settle(3)
            return ok
        }
        _ = tap(app.switches["chat-info-muted-toggle"].firstMatch, wait: 4); settle(2) // 取消静音
    }

    func test019_C_ChatListDeleteArchive() throws {
        try launchLoggedIn()
        _ = openTab("nav_chats")
        page("019_row_menu_archive_delete") {
            guard let row = chatRow(containing: peer) else { return false }
            row.press(forDuration: 1.2); settle(1)
            note("会话菜单: \(buttonLabels())")
            return any(L("chat_archive"), exact: true).exists
        }
        page("019_delete_chat_confirm") {
            let ok = tap(any(L("chat_delete"), exact: true), wait: 3); settle(2)
            return ok && byId("confirm-checkbox").waitForExistence(timeout: 4)
        }
        _ = tap(byId("confirm-cancel"), wait: 3); settle(1)
        page("019_archive_entry") {
            guard let row = chatRow(containing: peer) else { return false }
            row.press(forDuration: 1.2); settle(1)
            let ok = tap(any(L("chat_archive"), exact: true), wait: 3); settle(3)
            return ok && byId("chat-archive-entry").waitForExistence(timeout: 5)
        }
        page("019_archived_list") { let ok = tap(byId("chat-archive-entry")); settle(3); return ok }
        // 恢复：长按归档行 → 取消归档。
        let archived = app.descendants(matching: .any).matching(NSPredicate(format: "identifier BEGINSWITH 'archive.row.'")).firstMatch
        if archived.waitForExistence(timeout: 4) {
            archived.press(forDuration: 1.0); settle(1)
            _ = tap(any(L("v4_chat_unarchive"), exact: true), wait: 3); settle(3)
        }
        page("019_after_unarchive") { true }
    }

    func test019_D_QR() throws {
        try launchLoggedIn()
        page("019_my_qr_reset") {
            _ = openTab("nav_me")
            let ok = tapIdOrLabel("mine-my-qr-code", "my_qr_code"); settle(3)
            _ = scrollToFind(byId("my-qr-reset"))
            return ok && byId("my-qr-reset").exists
        }
        page("019_qr_reset_confirm") { let ok = tap(byId("my-qr-reset")); settle(1); return ok && app.alerts.firstMatch.waitForExistence(timeout: 3) }
        let cancel = app.alerts.buttons[L("cancel")]
        if cancel.exists { cancel.tap(); settle(1) }
    }

    private func openSettingsEntry(_ id: String, _ key: String) -> Bool {
        _ = openTab("settings")
        settle(1)
        return tapIdOrLabel(id, key)
    }

    func test019_E_Privacy() throws {
        try launchLoggedIn()
        page("019_settings_privacy_group_invite") {
            let ok = openSettingsEntry("settings-privacy", "v4_settings_privacy"); settle(3)
            _ = scrollToFind(byId("privacy-group-invite"))
            return ok && byId("privacy-group-invite").exists
        }
        page("019_privacy_group_exceptions") {
            let row = byId("privacy-exceptions-group")
            _ = scrollToFind(row)
            let ok = tap(row, wait: 3) || tap(any(L("v4_privacy_group_invite"), exact: true), wait: 3)
            settle(2)
            return ok
        }
    }

    func test019_F_DataStorage() throws {
        try launchLoggedIn()
        page("019_settings_data_storage") { let ok = openSettingsEntry("settings-data", "v4_settings_data"); settle(3); return ok }
        page("019_settings_data_auto_download") { app.swipeUp(); settle(2); return true }
    }

    func test019_G_AutoTranslate() throws {
        try launchLoggedIn()
        page("019_settings_auto_translate") { let ok = openSettingsEntry("settings-autoTranslate", "v4_auto_translate_title"); settle(3); return ok }
    }

    func test019_H_Feedback() throws {
        try launchLoggedIn()
        page("019_settings_feedback") { let ok = openSettingsEntry("settings-feedback", "feedback"); settle(3); return ok }
        page("019_settings_feedback_bottom") { app.swipeUp(); settle(2); return true }
    }
}

/// 015 阶段二 iOS（T062）：视口已读、已读闸门、回到底部未读数在模拟器上连本机 dev API 取证（模拟器证据，L2）。
///
/// 账号是本机 dev API 上一次性注册的 A/B（宿主机生成的 0600 凭据文件，路径经 `REDCODE_RW_CREDS` 传入，
/// xcodebuild 用 `TEST_RUNNER_` 前缀）；B 发消息、读 A 的未读数由测试进程直接调 HTTP 接口。缺凭据时跳过。
final class RedCodeIMReadWatermarkUITests: XCTestCase {
    private var app: XCUIApplication!
    private let env = ProcessInfo.processInfo.environment
    private var outDir: String { env["REDCODE_RW_OUT"] ?? NSTemporaryDirectory() }
    private var base: String { env["REDCODE_RW_API"] ?? "http://127.0.0.1:8010" }

    private struct Account { let username: String; let password: String; let id: String }
    private var accountA: Account!
    private var accountB: Account!
    private var roomID = ""
    private var tokens: [String: String] = [:]

    override func setUpWithError() throws {
        continueAfterFailure = false
        guard let path = env["REDCODE_RW_CREDS"], let data = FileManager.default.contents(atPath: path),
              let json = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              let a = json["A"] as? [String: Any], let b = json["B"] as? [String: Any], let room = json["room"] as? String
        else { throw XCTSkip("缺少 REDCODE_RW_CREDS") }
        func account(_ d: [String: Any]) -> Account {
            Account(username: d["username"] as? String ?? "", password: d["password"] as? String ?? "", id: d["id"] as? String ?? "")
        }
        accountA = account(a)
        accountB = account(b)
        roomID = room
        try FileManager.default.createDirectory(atPath: outDir, withIntermediateDirectories: true)
        app = XCUIApplication()
        app.launchEnvironment["REDCODE_API_BASE_URL"] = base
        app.launchEnvironment["REDCODE_WS_URL"] = base.replacingOccurrences(of: "http", with: "ws") + "/ws"
        addUIInterruptionMonitor(withDescription: "alerts") { alert in
            for name in ["Allow", "允许", "Permitir", "Not Now", "Ahora no", "以后"] where alert.buttons[name].exists {
                alert.buttons[name].tap(); return true
            }
            return false
        }
    }

    // MARK: HTTP（测试进程直接调本机 dev API）

    private func request(_ method: String, _ path: String, body: [String: Any]? = nil, token: String? = nil) -> (Int, Any?) {
        var req = URLRequest(url: URL(string: base + path)!)
        req.httpMethod = method
        req.setValue("application/json", forHTTPHeaderField: "Content-Type")
        if let token { req.setValue("Bearer \(token)", forHTTPHeaderField: "Authorization") }
        if let body { req.httpBody = try? JSONSerialization.data(withJSONObject: body) }
        let done = DispatchSemaphore(value: 0)
        var result: (Int, Any?) = (0, nil)
        URLSession.shared.dataTask(with: req) { data, response, _ in
            let status = (response as? HTTPURLResponse)?.statusCode ?? 0
            result = (status, data.flatMap { try? JSONSerialization.jsonObject(with: $0) })
            done.signal()
        }.resume()
        _ = done.wait(timeout: .now() + 15)
        return result
    }

    private func token(_ account: Account) -> String {
        if let cached = tokens[account.id] { return cached }
        let (_, payload) = request("POST", "/auth/login", body: ["username": account.username, "email": "", "password": account.password])
        let object = payload as? [String: Any]
        let token = object?["token"] as? String ?? object?["access_token"] as? String ?? ""
        tokens[account.id] = token
        return token
    }

    @discardableResult
    private func peerSends(_ count: Int, prefix: String) -> [String] {
        (1...count).compactMap { index in
            let (_, payload) = request(
                "POST", "/rooms/\(roomID)/messages",
                body: ["content": String(format: "%@ %02d", prefix, index)], token: token(accountB)
            )
            let object = payload as? [String: Any]
            return ((object?["message"] as? [String: Any])?["id"] ?? object?["id"]) as? String
        }
    }

    /// A 视角的会话未读数（服务端 `/chats`）。
    private func serverUnread() -> Int? {
        let (_, payload) = request("GET", "/chats", token: token(accountA))
        let chats = payload as? [[String: Any]] ?? ((payload as? [String: Any])?["chats"] as? [[String: Any]]) ?? []
        return chats.first { $0["room_id"] as? String == roomID }?["unread_count"] as? Int
    }

    private func waitUnread(timeout: TimeInterval = 10, _ predicate: (Int) -> Bool) -> Int? {
        let deadline = Date().addingTimeInterval(timeout)
        var last: Int?
        while Date() < deadline {
            last = serverUnread()
            if let last, predicate(last) { return last }
            sleep(1)
        }
        return last
    }

    // MARK: UI

    private func shot(_ name: String) {
        let image = XCUIScreen.main.screenshot()
        try? image.pngRepresentation.write(to: URL(fileURLWithPath: "\(outDir)/\(name).png"))
        let attachment = XCTAttachment(screenshot: image)
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
    }

    private func log(_ line: String) {
        print("[RW015] \(line)")
        let path = "\(outDir)/rw015.log"
        let old = (try? String(contentsOfFile: path, encoding: .utf8)) ?? ""
        try? (old + line + "\n").write(toFile: path, atomically: true, encoding: .utf8)
    }

    private func element(_ id: String) -> XCUIElement {
        app.descendants(matching: .any).matching(identifier: id).firstMatch
    }

    private func text(_ value: String) -> XCUIElement {
        // 气泡把正文与时间合成一个标签（“nuevo 01, 21:26”），按前缀匹配。
        app.descendants(matching: .any).matching(NSPredicate(format: "label BEGINSWITH %@", value)).firstMatch
    }

    /// 元素在屏幕上（List 已创建该行且可点），即在视口里。
    private func visible(_ value: String) -> Bool {
        let el = text(value)
        return el.exists && el.isHittable
    }

    /// 上一次运行留下的是别的一次性账号时先退出（只退出本测试自己登录的一次性账号）。
    private func logoutIfSignedIn() {
        let submit = app.buttons["auth.submit"]
        if submit.waitForExistence(timeout: 8) { return }
        let tab = element("bottom-tab-settings")
        guard tab.waitForExistence(timeout: 10) else { return }
        tab.tap(); sleep(1)
        let logout = element("logout")
        for _ in 0..<6 where !(logout.exists && logout.isHittable) { app.swipeUp(); usleep(300_000) }
        logout.tap()
        let alert = app.alerts.firstMatch
        if alert.waitForExistence(timeout: 5) { alert.buttons.element(boundBy: alert.buttons.count - 1).tap() }
        _ = submit.waitForExistence(timeout: 15)
    }

    private func loginIfNeeded() {
        logoutIfSignedIn()
        let submit = app.buttons["auth.submit"]
        guard submit.waitForExistence(timeout: 8) else { return }
        // 先勾协议（键盘弹出前），再输账号密码，最后用键盘回车提交。
        let checkbox = element("auth.terms.checkbox")
        if checkbox.waitForExistence(timeout: 3), !checkbox.isSelected { checkbox.tap(); sleep(1) }
        let account = app.textFields["auth.account.input"]
        XCTAssertTrue(account.waitForExistence(timeout: 5))
        account.tap(); account.typeText(accountA.username)
        let password = app.secureTextFields["auth.password.input"]
        password.tap(); sleep(1); password.typeText(accountA.password + "\n")
        sleep(2)
        if submit.exists, submit.isHittable { submit.tap() }
        // 未勾协议时提交会弹“同意并继续”。
        let agree = element("auth.terms-prompt.agree")
        if agree.waitForExistence(timeout: 3) { agree.tap() }
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        for _ in 0..<2 {
            for name in ["Allow", "允许", "Permitir", "以后", "Not Now", "Ahora no"] where springboard.buttons[name].waitForExistence(timeout: 2) {
                springboard.buttons[name].tap()
            }
        }
    }

    private func openChat() {
        let tab = element("bottom-tab-chats")
        if tab.waitForExistence(timeout: 15) { tab.tap(); sleep(1) }
        // 所有 Tab 根页同时在层级里：取可点的那一行。
        let rows = app.descendants(matching: .any).matching(identifier: "chat.row.\(roomID)")
        var row: XCUIElement?
        for _ in 0..<25 {
            row = rows.allElementsBoundByIndex.first { $0.exists && $0.isHittable }
            if row != nil { break }
            sleep(1)
        }
        guard let row else { return XCTFail("会话列表里没有与 B 的私聊") }
        row.tap()
        XCTAssertTrue(element("chat.composer.input").waitForExistence(timeout: 10))
    }

    /// 015 T060/T061：落点、视口已读、停在历史不标已读、后台不读回前台补报、回到底部未读数与首击跳第一条未读。
    func testReadWatermarkViewportFlow() throws {
        // 前置：A 已读过 25 条旧消息（多于一屏，才能翻到分隔条上方），B 再发 25 条未读
        // （服务端发送限流：同一房间每 10 秒 30 条，两批之间隔开）。
        let old = peerSends(25, prefix: "viejo")
        XCTAssertEqual(old.count, 25)
        let (status, _) = request("POST", "/rooms/\(roomID)/messages/read", body: ["message_id": old.last ?? ""], token: token(accountA))
        XCTAssertEqual(status, 200)
        sleep(11)
        XCTAssertEqual(peerSends(25, prefix: "nuevo").count, 25)
        XCTAssertEqual(waitUnread { $0 == 25 }, 25)

        app.launch()
        loginIfNeeded()
        openChat()
        sleep(4)
        shot("01_open_first_unread")

        // FR-020：落点第一条未读，分隔条在视口上部；会话末条不在视口里。
        let separator = element("chat.unread-separator")
        XCTAssertTrue(separator.exists && separator.isHittable, "未读分隔条应在视口里")
        let screen = app.windows.firstMatch.frame
        log("separator.midY=\(separator.frame.midY) screen.height=\(screen.height)")
        XCTAssertLessThan(separator.frame.midY, screen.midY, "分隔条应在视口上半部")
        XCTAssertTrue(visible("nuevo 01"))
        XCTAssertFalse(visible("nuevo 25"), "停在第一条未读：末条不在视口")

        // FR-021：只按视口内最新一条上报，服务端仍有未读（不把会话末条标已读）。
        let afterOpen = waitUnread { $0 < 25 }
        log("unread after open=\(afterOpen.map(String.init) ?? "nil")")
        XCTAssertGreaterThan(afterOpen ?? 0, 0, "停在历史位置：视口外的新消息不标已读")
        XCTAssertLessThan(afterOpen ?? 25, 25, "视口内的未读已上报")

        // FR-023：离开底部时回到底部按钮常驻，徽标是会话当前未读数。
        let button = element("chat.back-to-latest")
        XCTAssertTrue(button.waitForExistence(timeout: 5))
        log("button value=\(button.value ?? "")")
        XCTAssertTrue(element("chat.back-to-latest.badge").exists, "有未读时显示徽标")
        shot("02_back_to_latest_badge")

        // FR-022：停在历史位置时 B 再发 25 条：不强制滚到底部、不标已读（条数多于一屏，后面首击才看得出“不直接到底”）。
        let before = serverUnread() ?? 0
        XCTAssertEqual(peerSends(25, prefix: "historia").count, 25)
        sleep(4)
        XCTAssertFalse(visible("historia 25"), "新消息不强制滚到底部")
        let afterHistory = serverUnread()
        log("unread before=\(before) after-history=\(afterHistory.map(String.init) ?? "nil")")
        XCTAssertEqual(afterHistory, before + 25, "停在历史位置：新消息不标已读")
        shot("03_history_new_messages_not_read")

        // 往上翻进已读历史，第一条未读离开视口；第一次点按钮跳到第一条未读（置于视口上部），第二次回到底部。
        for _ in 0..<6 where separator.exists && separator.isHittable { app.swipeDown(); usleep(400_000) }
        sleep(1)
        XCTAssertFalse(separator.exists && separator.isHittable, "已翻到分隔条上方")
        shot("03b_scrolled_into_history")
        log("before first tap: server unread=\(serverUnread().map(String.init) ?? "nil") button=\(button.value ?? "")")
        button.tap()
        sleep(2)
        log("after first tap: server unread=\(serverUnread().map(String.init) ?? "nil")")
        shot("04_first_tap_first_unread")
        // 第一条未读 = 打开时视口已读水位之后的第一条（nuevo 序号 25 - 未读 + 1）。
        let firstUnread = String(format: "nuevo %02d", 25 - (afterOpen ?? 0) + 1)
        let target = text(firstUnread)
        log("first unread=\(firstUnread) minY=\(target.exists ? target.frame.minY : -1)")
        XCTAssertTrue(target.exists && target.isHittable, "第一次点击跳到第一条未读 \(firstUnread)")
        XCTAssertLessThan(target.frame.minY, screen.height * 0.35, "第一条未读置于视口上部")
        XCTAssertFalse(visible("historia 25"), "第一次点击不直接到底")
        XCTAssertTrue(button.exists && button.isHittable, "仍未到底：按钮还在")
        button.tap()
        sleep(3)
        shot("05_second_tap_bottom")
        XCTAssertTrue(visible("historia 25"), "第二次点击回到底部")
        XCTAssertEqual(waitUnread { $0 == 0 }, 0, "到底后视口已读推进到末条")

        // FR-022：在底部切到后台，B 发 3 条：后台不标已读；回前台按视口补报。
        XCUIDevice.shared.press(.home)
        sleep(2)
        peerSends(3, prefix: "fondo")
        sleep(5)
        let background = serverUnread()
        log("unread while background=\(background.map(String.init) ?? "nil")")
        XCTAssertEqual(background, 3, "scenePhase != .active 不标已读")
        app.activate()
        sleep(2)
        shot("06_foreground_catch_up")
        // 只补报视口内：后台期间列表未必跟随到底（模拟器实测末条可能停在视口外），视口外的仍算未读。
        let seen = (1...3).filter { visible(String(format: "fondo %02d", $0)) }.count
        let foreground = waitUnread { $0 == 3 - seen }
        log("fondo visible after foreground=\(seen) unread after foreground=\(foreground.map(String.init) ?? "nil")")
        XCTAssertGreaterThan(seen, 0)
        XCTAssertEqual(foreground, 3 - seen, "回前台按视口补报（只补视口内）")
    }
}

/// 按控件标识直达的页面巡检（只读、不登录、不发消息）：每个页面冷启动后按路径点进去、截图并核对页面标识。
/// 需要模拟器里已有登录态；输出目录用 `REDCODE_ACC_OUT`（xcodebuild 加 `TEST_RUNNER_` 前缀）。
/// 文件名以 `_OK` / `_MISS` 结尾；没有登记页面标识的页面记 `_SHOT`，以人工看图为准。
final class RedCodeIMPageTourUITests: XCTestCase {
    private var app: XCUIApplication!
    private let outDir = ProcessInfo.processInfo.environment["REDCODE_ACC_OUT"] ?? NSTemporaryDirectory()
    private var seq = 0

    private struct Stop {
        let name: String
        let path: [String]
        var expect: [String] = []
    }

    /// `label:文案` 按按钮文案前缀找（账号与安全页的行标识被页面标识覆盖，只能按文案）；其余按控件标识。
    private func el(_ id: String) -> XCUIElement {
        if id.hasPrefix("label:") {
            return app.buttons.matching(NSPredicate(format: "label BEGINSWITH %@", String(id.dropFirst(6)))).firstMatch
        }
        return app.descendants(matching: .any).matching(identifier: id).firstMatch
    }

    private func tapID(_ id: String) -> Bool {
        let target = el(id)
        guard target.waitForExistence(timeout: 8) else { return false }
        if id.hasPrefix("bottom-tab-") {
            // 底栏项报告为不可点，按坐标点。
            target.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5)).tap()
            sleep(1)
            return true
        }
        for _ in 0..<6 where !target.isHittable { app.swipeUp(); usleep(400_000) }
        guard target.isHittable else { return false }
        target.tap()
        sleep(1)
        return true
    }

    private func record(_ name: String, _ state: String) {
        seq += 1
        let file = String(format: "%@/%02d_%@_%@.png", outDir, seq, name, state)
        try? XCUIScreen.main.screenshot().pngRepresentation.write(to: URL(fileURLWithPath: file))
        print("[TOUR] \(state) \(name)")
    }

    private func run(_ stop: Stop) {
        app.terminate()
        app.launch()
        guard el("bottom-tab-chats").waitForExistence(timeout: 20) else { return record(stop.name, "MISS") }
        for id in stop.path where !tapID(id) { return record(stop.name + "@" + id, "MISS") }
        sleep(2)
        if stop.expect.isEmpty { return record(stop.name, "SHOT") }
        record(stop.name, stop.expect.contains { el($0).waitForExistence(timeout: 6) } ? "OK" : "MISS")
    }

    func testTour() throws {
        try FileManager.default.createDirectory(atPath: outDir, withIntermediateDirectories: true)
        continueAfterFailure = true
        app = XCUIApplication()
        let mine = "bottom-tab-mine", settings = "bottom-tab-settings", security = "mine-account-security"
        let stops = [
            Stop(name: "mine_favorites", path: [mine, "mine-favorites"], expect: ["favorites-list", "favorites-empty"]),
            Stop(name: "mine_my_qr", path: [mine, "mine-quick-my-qr-code"], expect: ["my-qr-code-screen"]),
            Stop(name: "account_security", path: [mine, security], expect: ["account-security-screen"]),
            Stop(name: "password", path: [mine, security, "label:修改密码"], expect: ["password-screen"]),
            Stop(name: "login_devices", path: [mine, security, "label:登录设备"], expect: ["login-devices-screen"]),
            Stop(name: "login_history", path: [mine, security, "label:登录记录"], expect: ["login-history-screen"]),
            Stop(name: "blocked_users", path: [mine, security, "label:黑名单"], expect: ["blocked-users-screen", "blocked-empty"]),
            Stop(name: "deactivate_view_only", path: [mine, security, "label:注销账号"], expect: ["deactivate-screen"]),
            Stop(name: "user_agreement", path: [mine, "mine-user-agreement"], expect: ["legal-document-screen"]),
            Stop(name: "privacy_policy", path: [mine, "mine-privacy-policy"], expect: ["legal-document-screen"]),
            Stop(name: "settings_notifications", path: [settings, "settings-notifications"], expect: ["notifications-screen"]),
            Stop(name: "settings_about", path: [settings, "settings-about"], expect: ["version-screen"]),
            Stop(name: "settings_favorites", path: [settings, "settings-favorites"], expect: ["favorites-list", "favorites-empty"]),
            Stop(name: "settings_devices", path: [settings, "settings-devices"], expect: ["login-devices-screen"]),
            Stop(name: "settings_subscription", path: [settings, "settings-subscription"]),
            Stop(name: "settings_appearance", path: [settings, "settings-appearance"]),
            Stop(name: "settings_folders", path: [settings, "settings-folders"]),
            Stop(name: "settings_language", path: [settings, "settings-language"]),
            Stop(name: "settings_stickers", path: [settings, "settings-stickers"]),
            Stop(name: "settings_auto_translate", path: [settings, "settings-auto-translate"], expect: ["auto-translate-screen"]),
            Stop(name: "new_group", path: ["chats-plus", "chats-plus-new-group"]),
            Stop(name: "new_chat", path: ["chats-plus", "chats-plus-new-chat"]),
            Stop(name: "groups_create", path: ["bottom-tab-contacts", "contacts.group-directory", "v4-groups-create"]),
            // 联系人资料页“发消息”（选没有未读的联系人，只打开不发送）。
            Stop(name: "contact_profile_message", path: ["bottom-tab-contacts", "label:Sofía", "contact-profile-message"], expect: ["chat.composer.input"]),
            Stop(name: "contact_profile", path: ["bottom-tab-contacts", "label:Sofía"]),
            Stop(name: "contacts_blocked", path: ["bottom-tab-contacts", "contacts.blocked"], expect: ["blocked-users-screen", "blocked-empty"]),
        ]
        let only = ProcessInfo.processInfo.environment["REDCODE_TOUR_ONLY"].map { $0.split(separator: ",").map(String.init) }
        for stop in stops where only?.contains(stop.name) ?? true { run(stop) }
    }
}

/// 键盘上顶复现：进入联系人 Sofía 的私聊（不发送任何消息），冷启动后第一次点输入框，分别在点击前后截图；
/// 再收起、重弹一次作对照。输出目录用 `REDCODE_ACC_OUT`。
final class RedCodeIMKeyboardUITests: XCTestCase {
    func testFirstKeyboardPushesList() throws {
        let app = XCUIApplication()
        app.terminate()
        app.launch()
        func el(_ id: String) -> XCUIElement { app.descendants(matching: .any).matching(identifier: id).firstMatch }
        func shot(_ name: String) {
            // 真机上测试进程写不到宿主路径：作为附件保存，事后从 xcresult 导出。
            let a = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
            a.name = name
            a.lifetime = .keepAlways
            add(a)
        }
        XCTAssertTrue(el("bottom-tab-chats").waitForExistence(timeout: 30))
        let row = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.' AND label BEGINSWITH 'cc009'")).firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 10))
        row.tap()
        let input = el("chat.composer.input")
        XCTAssertTrue(input.waitForExistence(timeout: 15))
        let delay = UInt32(ProcessInfo.processInfo.environment["REDCODE_KB_DELAY_MS"] ?? "3000") ?? 3000
        usleep(delay * 1000)
        shot("k0_before")
        input.tap()
        sleep(1)
        shot("k1_first_keyboard")
        hideKeyboardIfNeeded(app)
        sleep(1)
        shot("k2_hidden")
        input.tap()
        sleep(1)
        shot("k3_second_keyboard")
    }

    /// 进入会话再返回，重复两次：覆盖页面被弹出 / 销毁时的清理路径（曾在 iOS 15.4 上因销毁时改 State 崩溃）。
    func testEnterAndLeaveChatTwice() throws {
        let app = XCUIApplication()
        app.terminate()
        app.launch()
        func el(_ id: String) -> XCUIElement { app.descendants(matching: .any).matching(identifier: id).firstMatch }
        XCTAssertTrue(el("bottom-tab-chats").waitForExistence(timeout: 30))
        for round in 1...2 {
            let row = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'chat.row.' AND label BEGINSWITH 'cc009'")).firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 10), "round \(round) 会话行")
            row.tap()
            XCTAssertTrue(el("chat.composer.input").waitForExistence(timeout: 15), "round \(round) 进入会话")
            sleep(2)
            el("chat-back").tap()
            XCTAssertTrue(el("bottom-tab-chats").waitForExistence(timeout: 10), "round \(round) 返回列表")
            sleep(2)
        }
        XCTAssertEqual(app.state, .runningForeground, "App 仍在前台运行（未崩溃）")
    }

    private func hideKeyboardIfNeeded(_ app: XCUIApplication) {
        // 点消息列表上部空白区域收起键盘（同时验证点击收起入口）
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3)).tap()
    }
}
