import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

// 011 T046：连接状态提示（断网立即“等待网络”，未鉴权 3 秒后“连接中”，与 macOS 同一规则）与“回到底部”计数。

@MainActor
private final class StatusBox {
    var status: WebSocketConnectionStatus = .disconnected
    var now = Date(timeIntervalSince1970: 1_000)
}

@MainActor
final class ConnectionAndScrollToLatestTests: XCTestCase {
    // MARK: 规则

    func testStateRuleMatchesMacBanner() {
        XCTAssertEqual(RealtimeConnectionState.connectingGrace, 3)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: true, isAuthenticated: true), .hidden)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: true, isAuthenticated: false), .connecting)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: true, isAuthenticated: false, unauthenticatedFor: 2.9), .hidden)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: true, isAuthenticated: false, unauthenticatedFor: 3), .connecting)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: false, isAuthenticated: true, unauthenticatedFor: 0), .waitingForNetwork)
        XCTAssertEqual(RealtimeConnectionState.make(networkAvailable: false, isAuthenticated: false, unauthenticatedFor: 0), .waitingForNetwork)
    }

    // MARK: 观察器

    private func makeIndicator(_ box: StatusBox) -> RealtimeConnectionIndicator {
        RealtimeConnectionIndicator(readStatus: { box.status }, now: { box.now })
    }

    func testConnectingAppearsOnlyAfterGraceAndHidesWhenAuthenticated() async {
        let box = StatusBox()
        let indicator = makeIndicator(box)

        await indicator.poll()
        XCTAssertEqual(indicator.state, .hidden, "刚开始未鉴权不提示")
        box.now += 2.5
        await indicator.poll()
        XCTAssertEqual(indicator.state, .hidden, "2.5 秒仍在宽限内")
        box.now += 0.5
        await indicator.poll()
        XCTAssertEqual(indicator.state, .connecting, "持续 3 秒未鉴权显示连接中")

        box.status = .authenticated
        await indicator.poll()
        XCTAssertEqual(indicator.state, .hidden)

        // 再次断线：宽限从新的未鉴权时刻重新计时。
        box.status = .connecting
        box.now += 10
        await indicator.poll()
        XCTAssertEqual(indicator.state, .hidden)
        box.now += 3
        await indicator.poll()
        XCTAssertEqual(indicator.state, .connecting)
    }

    func testNetworkLossShowsWaitingImmediatelyAndRecovers() async {
        let box = StatusBox()
        box.status = .authenticated
        let indicator = makeIndicator(box)
        await indicator.poll()
        XCTAssertEqual(indicator.state, .hidden)

        indicator.updateNetwork(available: false)
        XCTAssertEqual(indicator.state, .waitingForNetwork, "断网立即提示，不等宽限")

        indicator.updateNetwork(available: true)
        XCTAssertEqual(indicator.state, .hidden, "网络恢复且仍已鉴权时收起")

        indicator.updateNetwork(available: false)
        box.status = .disconnected
        await indicator.poll()
        indicator.updateNetwork(available: true)
        XCTAssertEqual(indicator.state, .hidden, "网络刚恢复、重连在宽限内不提示连接中")
        box.now += 3
        await indicator.poll()
        XCTAssertEqual(indicator.state, .connecting)
    }

    func testDeactivateResetsToHidden() async {
        let box = StatusBox()
        let indicator = makeIndicator(box)
        indicator.updateNetwork(available: false)
        XCTAssertEqual(indicator.state, .waitingForNetwork)
        indicator.activate()
        XCTAssertTrue(indicator.isActive)
        indicator.deactivate()
        XCTAssertFalse(indicator.isActive)
        XCTAssertEqual(indicator.state, .hidden)
    }

    func testStatusTextsLocalizedInNineLanguages() {
        for key in ["v4_connection_connecting", "v4_connection_waiting_network", "v4_chat_new_messages_count"] {
            var seen = Set<String>()
            for language in AppLanguage.allCases {
                let text = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(text, key, "\(key) \(language)")
                seen.insert(text)
            }
            XCTAssertEqual(seen.count, AppLanguage.allCases.count, "\(key) 每种语言独立译文")
        }
        XCTAssertEqual(RedCodeL10n.string("v4_connection_waiting_network", language: .simplifiedChinese), "等待网络…")
        XCTAssertEqual(RedCodeL10n.string("v4_connection_connecting", language: .spanish), "Conectando…")
        XCTAssertEqual(RedCodeL10n.format("v4_chat_new_messages_count", 3, language: .simplifiedChinese), "3 条新消息")
    }

    // MARK: 回到底部

    private func message(_ id: String, from sender: String) -> ChatMessage {
        ChatMessage(id: id, roomID: "r", senderID: sender, senderName: sender, content: id, timestamp: Date())
    }

    func testFollowsLatestWhileAtBottom() {
        var state = V4ScrollToLatest()
        XCTAssertTrue(state.messagesChanged([message("1", from: "u2")], currentUserID: "me"), "首屏滚到最新")
        XCTAssertTrue(state.messagesChanged([message("1", from: "u2"), message("2", from: "u2")], currentUserID: "me"))
        XCTAssertEqual(state.unseenCount, 0)
    }

    func testCountsIncomingWhileScrolledUpAndClearsAtBottom() {
        var state = V4ScrollToLatest()
        var messages = [message("1", from: "u2")]
        _ = state.messagesChanged(messages, currentUserID: "me")
        state.bottomDisappeared()
        XCTAssertFalse(state.isAtBottom)

        messages += [message("2", from: "u2"), message("3", from: "u3")]
        XCTAssertFalse(state.messagesChanged(messages, currentUserID: "me"), "上翻时不打断阅读")
        XCTAssertEqual(state.unseenCount, 2)
        messages.append(message("4", from: "u2"))
        XCTAssertFalse(state.messagesChanged(messages, currentUserID: "me"))
        XCTAssertEqual(state.unseenCount, 3)

        state.bottomAppeared()
        XCTAssertTrue(state.isAtBottom)
        XCTAssertEqual(state.unseenCount, 0, "回到底部清零")
    }

    func testOwnMessageJumpsToLatestAndJumpButtonClears() {
        var state = V4ScrollToLatest()
        var messages = [message("1", from: "u2")]
        _ = state.messagesChanged(messages, currentUserID: "me")
        state.bottomDisappeared()
        messages.append(message("2", from: "u2"))
        _ = state.messagesChanged(messages, currentUserID: "me")
        XCTAssertEqual(state.unseenCount, 1)

        messages.append(message("3", from: "me"))
        XCTAssertTrue(state.messagesChanged(messages, currentUserID: "me"), "本人发出：回到最新")
        XCTAssertEqual(state.unseenCount, 0)

        messages.append(message("4", from: "u2"))
        _ = state.messagesChanged(messages, currentUserID: "me")
        XCTAssertEqual(state.unseenCount, 1)
        state.jumpedToLatest()
        XCTAssertEqual(state.unseenCount, 0)
    }

    func testFirstIncomingAfterTimelineAppearsIsCounted() {
        var state = V4ScrollToLatest()
        let messages = [message("1", from: "u2"), message("2", from: "me")]
        state.timelineAppeared(messages)
        state.bottomDisappeared()
        XCTAssertFalse(state.messagesChanged(messages + [message("3", from: "u2")], currentUserID: "me"),
                       "时间线出现后的第一条新消息不再当成首屏强制滚到底")
        XCTAssertEqual(state.unseenCount, 1)
    }

    func testMessageInsertedBeforeLastStillCounts() {
        var state = V4ScrollToLatest()
        let now = Date()
        func at(_ id: String, _ offset: TimeInterval) -> ChatMessage {
            ChatMessage(id: id, roomID: "r", senderID: "u2", senderName: "u2", content: id, timestamp: now.addingTimeInterval(offset))
        }
        state.timelineAppeared([at("1", -60)])
        state.bottomDisappeared()
        _ = state.messagesChanged([at("1", -60), at("3", 0)], currentUserID: "me")
        // 同一秒到达的消息排序后插在末条之前（实测 iOS 夹具：3 条里漏计 1 条）。
        XCTAssertFalse(state.messagesChanged([at("1", -60), at("2", 0), at("3", 0)], currentUserID: "me"))
        XCTAssertEqual(state.unseenCount, 2)
    }

    func testRemovalsDoNotScrollOrCount() {
        var state = V4ScrollToLatest()
        let messages = [message("1", from: "u2"), message("2", from: "u2"), message("3", from: "u2")]
        _ = state.messagesChanged(messages, currentUserID: "me")
        state.bottomDisappeared()
        XCTAssertFalse(state.messagesChanged([messages[0], messages[2]], currentUserID: "me"), "中间消息被删除不滚动")
        XCTAssertFalse(state.messagesChanged([messages[0]], currentUserID: "me"), "最新一条被撤回且不在底部时保持位置")
        XCTAssertEqual(state.unseenCount, 0)
    }
}
