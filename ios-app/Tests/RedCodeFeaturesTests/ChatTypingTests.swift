import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// D14“正在输入”：本人上报（节流、空闲、清空、离开、隐私开关）与对方显示（事件、过期、本人过滤、重连清空）。
@MainActor
final class ChatTypingTests: XCTestCase {
    private final class Clock: @unchecked Sendable {
        var date = Date(timeIntervalSince1970: 1_000)
        func advance(_ seconds: TimeInterval) { date = date.addingTimeInterval(seconds) }
    }

    private actor Sent {
        private(set) var frames: [String] = []
        func add(_ room: String, _ on: Bool) { frames.append("\(room):\(on)") }
    }

    private func makeOutput(
        clock: Clock = Clock(),
        idle: TimeInterval = 5,
        enabled: @escaping @MainActor () -> Bool = { true }
    ) -> (ChatTypingOutput, Sent, Clock) {
        let sent = Sent()
        let output = ChatTypingOutput(
            policy: ChatTypingPolicy(throttle: 3, idle: idle),
            now: { clock.date },
            isEnabled: enabled,
            send: { room, on in await sent.add(room, on) }
        )
        return (output, sent, clock)
    }

    func testFirstKeystrokeSendsTrueAndRepeatsAreThrottled() async {
        let (output, sent, clock) = makeOutput()
        output.textChanged(roomID: "r1", text: "h")
        output.textChanged(roomID: "r1", text: "he")
        clock.advance(2.9)
        output.textChanged(roomID: "r1", text: "hel")
        await output.drainForTests()
        var frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true"])
        clock.advance(0.2)
        output.textChanged(roomID: "r1", text: "hell")
        await output.drainForTests()
        frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:true"])
        output.stop()
    }

    func testClearingTextSendsFalse() async {
        let (output, sent, _) = makeOutput()
        output.textChanged(roomID: "r1", text: "hi")
        output.textChanged(roomID: "r1", text: "  ")
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false"])
        XCTAssertNil(output.activeRoomID)
    }

    func testEmptyTextNeverSendsWhenNotTyping() async {
        let (output, sent, _) = makeOutput()
        output.textChanged(roomID: "r1", text: "")
        output.stop()
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertTrue(frames.isEmpty)
    }

    func testIdleTimeoutSendsFalseOnce() async throws {
        let (output, sent, _) = makeOutput(idle: 0.05)
        output.textChanged(roomID: "r1", text: "hi")
        try await Task.sleep(nanoseconds: 300_000_000)
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false"])
    }

    func testKeepTypingPostponesIdleStop() async throws {
        let (output, sent, _) = makeOutput(idle: 0.2)
        output.textChanged(roomID: "r1", text: "a")
        try await Task.sleep(nanoseconds: 120_000_000)
        output.textChanged(roomID: "r1", text: "ab")
        try await Task.sleep(nanoseconds: 120_000_000)
        var frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true"], "第二次输入应推迟空闲收尾")
        try await Task.sleep(nanoseconds: 250_000_000)
        await output.drainForTests()
        frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false"])
    }

    func testSendAndLeaveSendFalseAndLeaveIgnoresOtherRoom() async {
        let (output, sent, _) = makeOutput()
        output.textChanged(roomID: "r1", text: "hi")
        output.stop(roomID: "other")
        XCTAssertEqual(output.activeRoomID, "r1")
        output.stop(roomID: "r1")
        output.stop(roomID: "r1")
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false"])
    }

    func testSwitchingRoomClosesPreviousRoom() async {
        let (output, sent, _) = makeOutput()
        output.textChanged(roomID: "r1", text: "hi")
        output.textChanged(roomID: "r2", text: "yo")
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false", "r2:true"])
        output.stop()
    }

    func testPrivacySwitchOffSendsNothing() async {
        let (output, sent, _) = makeOutput(enabled: { false })
        output.textChanged(roomID: "r1", text: "hi")
        output.stop()
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertTrue(frames.isEmpty)
        XCTAssertNil(output.activeRoomID)
    }

    func testPrivacySwitchTurnedOffMidTypingClosesState() async {
        var enabled = true
        let (output, sent, _) = makeOutput(enabled: { enabled })
        output.textChanged(roomID: "r1", text: "hi")
        enabled = false
        output.textChanged(roomID: "r1", text: "hi!")
        await output.drainForTests()
        let frames = await sent.frames
        XCTAssertEqual(frames, ["r1:true", "r1:false"])
    }

    // MARK: 对方输入显示

    func testTypingUpdateShowsAndFalseRemoves() {
        let clock = Clock()
        let tracker = ChatTypingTracker(now: { clock.date })
        tracker.currentUserID = "me"
        tracker.apply(roomID: "r1", userID: "u2", isTyping: true, expiresInMs: 6000)
        XCTAssertEqual(tracker.typingUserIDs(roomID: "r1"), ["u2"])
        XCTAssertTrue(tracker.typingUserIDs(roomID: "r2").isEmpty)
        tracker.apply(roomID: "r1", userID: "u2", isTyping: false, expiresInMs: 0)
        XCTAssertTrue(tracker.typingUserIDs(roomID: "r1").isEmpty)
        XCTAssertTrue(tracker.typers.isEmpty)
    }

    func testOwnTypingIsIgnored() {
        let tracker = ChatTypingTracker()
        tracker.currentUserID = "me"
        tracker.apply(roomID: "r1", userID: "me", isTyping: true, expiresInMs: 6000)
        XCTAssertTrue(tracker.typers.isEmpty)
    }

    func testTypingExpiresAfterServerTTLAndPruneClears() {
        let clock = Clock()
        let tracker = ChatTypingTracker(now: { clock.date })
        tracker.apply(roomID: "r1", userID: "u2", isTyping: true, expiresInMs: 6000)
        clock.advance(5.9)
        XCTAssertEqual(tracker.typingUserIDs(roomID: "r1"), ["u2"])
        clock.advance(0.2)
        XCTAssertTrue(tracker.typingUserIDs(roomID: "r1").isEmpty)
        tracker.prune()
        XCTAssertTrue(tracker.typers.isEmpty)
    }

    func testRenewExtendsAndMissingTTLUsesDefaultAndHugeTTLIsCapped() {
        let clock = Clock()
        let tracker = ChatTypingTracker(now: { clock.date })
        tracker.apply(roomID: "r1", userID: "u2", isTyping: true, expiresInMs: 6000)
        clock.advance(4)
        tracker.apply(roomID: "r1", userID: "u2", isTyping: true, expiresInMs: 6000)
        clock.advance(4)
        XCTAssertEqual(tracker.typingUserIDs(roomID: "r1"), ["u2"], "续期后仍有效")
        tracker.apply(roomID: "r1", userID: "u3", isTyping: true, expiresInMs: nil)
        clock.advance(5.9)
        XCTAssertEqual(tracker.typingUserIDs(roomID: "r1"), ["u3"], "缺省 6 秒")
        tracker.apply(roomID: "r1", userID: "u4", isTyping: true, expiresInMs: 600_000)
        clock.advance(15.1)
        XCTAssertTrue(tracker.typingUserIDs(roomID: "r1").isEmpty, "上限 15 秒")
    }

    func testExpiryTimerRemovesEntryWithoutManualPrune() async throws {
        let tracker = ChatTypingTracker()
        tracker.apply(roomID: "r1", userID: "u2", isTyping: true, expiresInMs: 100)
        XCTAssertFalse(tracker.typers.isEmpty)
        try await Task.sleep(nanoseconds: 400_000_000)
        XCTAssertTrue(tracker.typers.isEmpty)
    }

    func testGroupMultipleTypersKeepArrivalOrder() {
        let tracker = ChatTypingTracker()
        tracker.apply(roomID: "g", userID: "u3", isTyping: true, expiresInMs: 6000)
        tracker.apply(roomID: "g", userID: "u2", isTyping: true, expiresInMs: 6000)
        XCTAssertEqual(tracker.typingUserIDs(roomID: "g"), ["u3", "u2"])
        tracker.clear()
        XCTAssertTrue(tracker.typers.isEmpty)
    }

    // MARK: 文案

    func testSubtitleTextPrivateAndGroup() {
        let names = ["u2": "Li Na", "u3": "Wang", "u4": "Zhao"]
        XCTAssertNil(ChatTypingText.subtitle(userIDs: [], isGroup: false, nameFor: { names[$0] }))
        XCTAssertEqual(
            ChatTypingText.subtitle(userIDs: ["u2"], isGroup: false, nameFor: { names[$0] }),
            RedCodeL10n.string("v4_chat_typing")
        )
        let one = ChatTypingText.subtitle(userIDs: ["u2"], isGroup: true, nameFor: { names[$0] })
        XCTAssertEqual(one, RedCodeL10n.format("v4_chat_typing_named", "Li Na"))
        let many = ChatTypingText.subtitle(userIDs: ["u2", "u3", "u4"], isGroup: true, nameFor: { names[$0] })
        XCTAssertEqual(many, RedCodeL10n.format("v4_chat_typing_named", "Li Na, Wang +1"))
        // 成员名解析不到：退回无名文案。
        XCTAssertEqual(
            ChatTypingText.subtitle(userIDs: ["x"], isGroup: true, nameFor: { _ in nil }),
            RedCodeL10n.string("v4_chat_typing")
        )
    }

    func testAllLanguagesHaveTypingStrings() {
        for language in AppLanguage.allCases {
            let plain = RedCodeL10n.string("v4_chat_typing", language: language)
            let named = RedCodeL10n.format("v4_chat_typing_named", "X", language: language)
            XCTAssertNotEqual(plain, "v4_chat_typing", "\(language)")
            XCTAssertTrue(named.contains("X"), "\(language)")
            XCTAssertNotEqual(named, "v4_chat_typing_named", "\(language)")
        }
    }
}
