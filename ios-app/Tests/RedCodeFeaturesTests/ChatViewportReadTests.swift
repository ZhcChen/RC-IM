import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 015 阶段二 iOS（T060/T061）：视口已读、已读闸门、回到底部未读数、本人 `unread_count` 覆盖、撤回已读通知、Tab 角标不计静音。
@MainActor
final class ChatViewportReadTests: XCTestCase {
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    private func msg(
        _ index: Int,
        sender: String = "peer",
        type: ChatMessageType = .text,
        deleted: Bool = false,
        status: ChatMessageStatus? = .sent,
        id: String? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: id ?? String(format: "m%03d", index), roomID: "r1", senderID: sender, senderName: sender,
            content: "msg \(index)", messageType: type, status: status,
            timestamp: base.addingTimeInterval(Double(index)), isDeleted: deleted
        )
    }

    private func readyState(visible ids: [String]) -> ChatViewportReadState {
        var state = ChatViewportReadState()
        state.isAppActive = true
        state.isPageVisible = true
        state.isPositionSettled = true
        ids.forEach { state.rowAppeared($0) }
        return state
    }

    // MARK: 纯状态

    func testTargetIsLatestVisibleIncomingNotLatestInConversation() {
        let messages = (1...10).map { msg($0) }
        let state = readyState(visible: ["m003", "m004", "m005"])
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m005", "停在历史位置：只报视口内最新一条，不报会话末条 m010")
    }

    func testNoTargetWhenBackgroundPageHiddenOrPositionNotSettled() {
        let messages = [msg(1), msg(2)]
        var state = readyState(visible: ["m001", "m002"])
        state.isAppActive = false
        XCTAssertNil(state.target(in: messages, currentUserID: "me"), "scenePhase != .active 不标已读")
        state.isAppActive = true
        state.isPageVisible = false
        XCTAssertNil(state.target(in: messages, currentUserID: "me"), "会话页不可见不标已读")
        state.isPageVisible = true
        state.isPositionSettled = false
        XCTAssertNil(state.target(in: messages, currentUserID: "me"), "首屏定位前扫过的行不算看到")
        state.isPositionSettled = true
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m002")
    }

    func testOwnSystemDeletedLocalAndFailedMessagesAreNotTargets() {
        let messages = [
            msg(1),
            msg(2, sender: "me"),
            msg(3, type: .system),
            msg(4, deleted: true),
            msg(5, id: "local-abc"),
            msg(6, status: .failed),
            msg(7, status: .sending),
        ]
        let state = readyState(visible: messages.map(\.id))
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m001")
    }

    func testWatermarkOnlyMovesForwardAndRowsLeavingViewportAreDropped() {
        let messages = (1...6).map { msg($0) }
        var state = readyState(visible: ["m004", "m005"])
        state.acknowledge(ChatViewportReadState.key(messages[4]))
        XCTAssertNil(state.target(in: messages, currentUserID: "me"), "不比已确认水位新的不再报")
        state.acknowledge(ChatViewportReadState.key(messages[1]))
        XCTAssertNil(state.target(in: messages, currentUserID: "me"), "水位不后退")
        state.rowAppeared("m006")
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m006", "离开底部后往下翻也按视口推进")
        state.rowDisappeared("m006")
        XCTAssertNil(state.target(in: messages, currentUserID: "me"))
    }

    func testInitialWatermarkFollowsServerReadPosition() {
        let messages = (1...5).map { msg($0) }
        XCTAssertEqual(
            ChatViewportReadState.initialWatermark(messages: messages, lastReadMessageID: nil, lastReadAt: nil, unreadCount: 0)?.key.id,
            "m005", "没有未读：已加载的全部视为已读"
        )
        let byTime = ChatViewportReadState.initialWatermark(
            messages: messages, lastReadMessageID: "m001", lastReadAt: base.addingTimeInterval(3), unreadCount: 2
        )
        XCTAssertEqual(byTime?.date, base.addingTimeInterval(3), "优先服务端水位时间")
        var state = readyState(visible: ["m003", "m004"])
        state.acknowledge(byTime!.key)
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m004", "与水位同一时刻的 m003 算已读")
        XCTAssertEqual(
            ChatViewportReadState.initialWatermark(messages: messages, lastReadMessageID: "m002", lastReadAt: nil, unreadCount: 3)?.key.id,
            "m002"
        )
        XCTAssertNil(ChatViewportReadState.initialWatermark(messages: messages, lastReadMessageID: "gone", lastReadAt: nil, unreadCount: 3))
    }

    func testOutcomeClassification() {
        XCTAssertEqual(ChatViewportReadOutcome.classify(NetworkFailure(kind: .forbidden, message: "", statusCode: 403)), .rejected)
        XCTAssertEqual(ChatViewportReadOutcome.classify(NetworkFailure(kind: .notFound, message: "", statusCode: 404)), .rejected)
        XCTAssertEqual(ChatViewportReadOutcome.classify(NetworkFailure(kind: .server, message: "", statusCode: 503)), .failed)
        XCTAssertEqual(ChatViewportReadOutcome.classify(NetworkFailure(kind: .server, message: "", statusCode: 429)), .failed)
        XCTAssertEqual(ChatViewportReadOutcome.classify(URLError(.timedOut)), .failed)
    }

    // MARK: 上报器

    @MainActor private final class Recorder {
        var reported: [String] = []
        var sleeps: [TimeInterval] = []
        var errors: [Error] = []
    }

    private func makeReporter(
        messages: @escaping @MainActor () -> [ChatMessage],
        watermark: ChatViewportReadWatermark? = nil,
        recorder: Recorder
    ) -> ChatViewportReadReporter {
        let reporter = ChatViewportReadReporter(sleep: { [recorder] seconds in
            await MainActor.run { recorder.sleeps.append(seconds) }
            await Task.yield()
        })
        reporter.configure(currentUserID: "me", initialWatermark: watermark, messages: messages) { [recorder] message in
            if !recorder.errors.isEmpty { throw recorder.errors.removeFirst() }
            recorder.reported.append(message.id)
        }
        return reporter
    }

    private func drain(_ reporter: ChatViewportReadReporter) async {
        for _ in 0..<50 {
            guard let task = reporter.pendingTask else { return }
            await task.value
        }
    }

    private func makeReady(_ reporter: ChatViewportReadReporter) {
        reporter.setAppActive(true)
        reporter.setPageVisible(true)
        reporter.setPositionSettled(true)
    }

    func testReporterThrottlesAppearancesIntoOneReportOfLatestVisible() async {
        let messages = (1...10).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        makeReady(reporter)
        reporter.rowAppeared("m002")
        reporter.rowAppeared("m003")
        reporter.rowAppeared("m004")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m004"], "节流期内多次出现合并为一次，按到期时的视口上报")
        XCTAssertEqual(recorder.sleeps.first, 0.4)
        XCTAssertEqual(reporter.reportCount, 1)
    }

    func testReporterTrustsRealVisibleRowsOverAppearanceRecords() async {
        let messages = (1...10).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        // 倒排列表首屏先排出最新几行（m008~m010 记为出现过），随后跳到未读处，行的消失回调没有跟上；
        // 列表此刻真正在屏上的只有 m003、m004。
        var realVisible: Set<String>? = ["m003", "m004"]
        reporter.visibleRowsProvider = { realVisible }
        ["m008", "m009", "m010", "m003", "m004"].forEach { reporter.rowAppeared($0) }
        makeReady(reporter)
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m004"], "只报到真正在屏上的最新一条，不报出现过但已不在屏上的 m010")

        // 排定之后、节流到期之前视口又变了：按到期时的真实可见行上报。
        realVisible = ["m005", "m006"]
        reporter.rowAppeared("m006")
        realVisible = ["m006", "m007"]
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m004", "m007"])

        // 真实可见行里没有比水位更新的：行出现回调不触发上报。
        realVisible = ["m002"]
        reporter.rowAppeared("m010")
        XCTAssertNil(reporter.pendingTask)
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m004", "m007"])
    }

    func testReporterFallsBackToAppearanceRecordsWhenRealVisibleRowsUnavailable() async {
        let messages = (1...10).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        // 还没找到系统列表（或结构对不上）时返回 nil：沿用行出现 / 消失的记录，不清空视口。
        reporter.visibleRowsProvider = { nil }
        makeReady(reporter)
        reporter.rowAppeared("m002")
        reporter.rowAppeared("m003")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m003"])
    }

    func testReporterDoesNotReportInBackgroundAndCatchesUpOnlyViewportOnForeground() async {
        let messages = (1...10).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, watermark: ChatViewportReadWatermark(readUntil: base.addingTimeInterval(5)), recorder: recorder)
        makeReady(reporter)
        reporter.setAppActive(false)
        // 后台期间新消息追加到底部并进入视口（在底部时列表跟随）。
        reporter.rowAppeared("m006")
        reporter.rowAppeared("m007")
        await drain(reporter)
        XCTAssertTrue(recorder.reported.isEmpty, "后台不标已读")
        reporter.rowDisappeared("m006")
        reporter.setAppActive(true)
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m007"], "回前台只补报视口内（m008~m010 不在视口里）")
    }

    func testReporterCancelsPendingWhenGoingToBackground() async {
        let messages = [msg(1)]
        let recorder = Recorder()
        let gate = AsyncGate()
        let reporter = ChatViewportReadReporter(sleep: { _ in await gate.wait() })
        reporter.configure(currentUserID: "me", initialWatermark: nil, messages: { messages }) { message in
            recorder.reported.append(message.id)
        }
        makeReady(reporter)
        reporter.rowAppeared("m001")
        let pending = reporter.pendingTask
        XCTAssertNotNil(pending)
        reporter.setAppActive(false)
        await gate.open()
        await pending?.value
        XCTAssertTrue(recorder.reported.isEmpty, "节流期间切后台：排定的上报作废")
    }

    func testReporterRetriesFailuresWithBackoffThenSucceeds() async {
        let messages = [msg(1), msg(2)]
        let recorder = Recorder()
        recorder.errors = [URLError(.notConnectedToInternet), NetworkFailure(kind: .server, message: "", statusCode: 502)]
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        makeReady(reporter)
        reporter.rowAppeared("m002")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m002"], "失败后退避重试直到成功")
        XCTAssertEqual(recorder.sleeps, [0.4, 1, 2], "节流 0.4s，随后按 1s、2s 退避")
        XCTAssertEqual(reporter.reportCount, 1)
    }

    func testRejectedTargetIsNotRetriedButNewerMessageIsReported() async {
        var messages = [msg(1), msg(2)]
        let recorder = Recorder()
        recorder.errors = [NetworkFailure(kind: .forbidden, message: "", statusCode: 403)]
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        makeReady(reporter)
        reporter.rowAppeared("m002")
        await drain(reporter)
        XCTAssertTrue(recorder.reported.isEmpty)
        XCTAssertEqual(recorder.sleeps, [0.4], "被拒（403）不重试同一水位")
        messages.append(msg(3))
        reporter.rowAppeared("m003")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m003"])
    }

    func testOnReportedFiresAndOwnReadFromOtherDeviceSuppressesOlderReports() async {
        let messages = (1...6).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        var callbacks: [String] = []
        reporter.onReported = { callbacks.append($0.id) }
        makeReady(reporter)
        reporter.acknowledge(ChatViewportReadWatermark(readUntil: base.addingTimeInterval(4)))
        reporter.rowAppeared("m003")
        reporter.rowAppeared("m004")
        await drain(reporter)
        XCTAssertTrue(recorder.reported.isEmpty, "他端已读到 m004：视口内更早的不再上报")
        reporter.rowAppeared("m005")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m005"])
        XCTAssertEqual(callbacks, ["m005"])
        XCTAssertEqual(reporter.acknowledgedWatermark?.id, "m005")
    }

    func testResetDiscardsInFlightResultAndStopsReporting() async {
        let messages = [msg(1), msg(2)]
        let gate = AsyncGate()
        var reported: [String] = []
        var callbacks = 0
        let reporter = ChatViewportReadReporter(sleep: { _ in })
        reporter.configure(currentUserID: "me", initialWatermark: nil, messages: { messages }) { message in
            await gate.wait()
            reported.append(message.id)
        }
        reporter.onReported = { _ in callbacks += 1 }
        makeReady(reporter)
        reporter.rowAppeared("m001")
        let pending = reporter.pendingTask
        try? await Task.sleep(nanoseconds: 20_000_000)
        reporter.reset()
        await gate.open()
        await pending?.value
        XCTAssertEqual(callbacks, 0, "离开会话后在途结果不再回调")
        reporter.rowAppeared("m002")
        XCTAssertNil(reporter.pendingTask, "离开会话后不再排定上报")
        XCTAssertNil(reporter.currentTarget)
    }

    // MARK: 时间线锚点（FR-020）与第一条未读（FR-023）

    func testUnreadAnchorUsesServerReadAtBeforeCountingFromEnd() {
        let messages = (1...8).map { msg($0, sender: $0 == 6 ? "me" : "peer") }
        // 服务端水位在 m003；本地未读数（5）偏大时也不按末尾倒数。
        XCTAssertEqual(
            V4ChatTimeline.unreadAnchorID(
                messages: messages, lastReadMessageID: nil, lastReadAt: base.addingTimeInterval(3),
                unreadCount: 7, currentUserID: "me"
            ),
            "m004"
        )
        // 水位早于已加载范围：数不准，回退按未读数倒数。
        XCTAssertEqual(
            V4ChatTimeline.unreadAnchorID(
                messages: Array(messages.suffix(3)), lastReadMessageID: nil, lastReadAt: base,
                unreadCount: 1, currentUserID: "me"
            ),
            "m008"
        )
        XCTAssertNil(V4ChatTimeline.unreadAnchorID(messages: messages, lastReadMessageID: nil, lastReadAt: base, unreadCount: 0, currentUserID: "me"))
    }

    /// 首屏最终定位前的预计落点：只在依据可靠时给出，不按未读数从末尾倒数。
    func testProvisionalLandingBeforeAnchorResolves() {
        let messages = (1...8).map { msg($0, sender: $0 == 6 ? "me" : "peer") }
        // 已读位置在已加载消息里：其后第一条他人消息（与最终定位同一条）。
        XCTAssertEqual(
            V4ChatTimeline.provisionalLanding(
                messages: messages, mentionTargetID: nil, lastReadMessageID: "m005", unreadCount: 2, currentUserID: "me"
            ),
            V4ChatTimeline.ProvisionalLanding(unreadAnchorID: "m007", mentionID: nil)
        )
        XCTAssertEqual(
            V4ChatTimeline.unreadAnchorID(messages: messages, lastReadMessageID: "m005", unreadCount: 2, currentUserID: "me"),
            "m007"
        )
        // 只有本机缓存、未读消息还没拉到（已读位置是最后一条）：给不出落点，不能按未读数倒数到已读消息上。
        XCTAssertNil(V4ChatTimeline.provisionalLanding(
            messages: messages, mentionTargetID: nil, lastReadMessageID: "m008", unreadCount: 3, currentUserID: "me"
        ))
        // 已读位置不在已加载范围、也没有水位时间：不猜。
        XCTAssertNil(V4ChatTimeline.provisionalLanding(
            messages: messages, mentionTargetID: nil, lastReadMessageID: "gone", unreadCount: 3, currentUserID: "me"
        ))
        // 已加载范围覆盖到水位时间：取水位之后第一条。
        XCTAssertEqual(
            V4ChatTimeline.provisionalLanding(
                messages: messages, mentionTargetID: nil, lastReadMessageID: nil, lastReadAt: base.addingTimeInterval(3),
                unreadCount: 4, currentUserID: "me"
            )?.unreadAnchorID,
            "m004"
        )
        // 水位早于已加载范围：不猜。
        XCTAssertNil(V4ChatTimeline.provisionalLanding(
            messages: Array(messages.suffix(3)), mentionTargetID: nil, lastReadMessageID: nil, lastReadAt: base,
            unreadCount: 1, currentUserID: "me"
        ))
        // 没有未读：没有落点。
        XCTAssertNil(V4ChatTimeline.provisionalLanding(
            messages: messages, mentionTargetID: nil, lastReadMessageID: "m005", unreadCount: 0, currentUserID: "me"
        ))
        XCTAssertNil(V4ChatTimeline.provisionalLanding(
            messages: [], mentionTargetID: "m007", lastReadMessageID: "m005", unreadCount: 2, currentUserID: "me"
        ))
    }

    /// 未读 @ 已在已加载消息里时落到它；没加载到时只给未读分隔线。
    func testProvisionalLandingPrefersLoadedMention() {
        let messages = (1...8).map { msg($0) }
        XCTAssertEqual(
            V4ChatTimeline.provisionalLanding(
                messages: messages, mentionTargetID: "m007", lastReadMessageID: "m004", unreadCount: 4, currentUserID: "me"
            ),
            V4ChatTimeline.ProvisionalLanding(unreadAnchorID: "m005", mentionID: "m007")
        )
        XCTAssertEqual(
            V4ChatTimeline.provisionalLanding(
                messages: messages, mentionTargetID: "older", lastReadMessageID: "m004", unreadCount: 4, currentUserID: "me"
            ),
            V4ChatTimeline.ProvisionalLanding(unreadAnchorID: "m005", mentionID: nil)
        )
        // 分隔线判断不出、但 @ 目标已加载：仍先落到 @。
        XCTAssertEqual(
            V4ChatTimeline.provisionalLanding(
                messages: messages, mentionTargetID: "m007", lastReadMessageID: "gone", unreadCount: 4, currentUserID: "me"
            ),
            V4ChatTimeline.ProvisionalLanding(unreadAnchorID: nil, mentionID: "m007")
        )
    }

    func testFirstUnreadTargetFollowsAcknowledgedWatermark() {
        let messages = (1...8).map { msg($0) }
        XCTAssertEqual(
            V4ChatTimeline.firstUnreadID(messages: messages, readUntil: base.addingTimeInterval(5), readUntilID: "m005", unreadCount: 3, currentUserID: "me"),
            "m006"
        )
        XCTAssertEqual(
            V4ChatTimeline.firstUnreadID(messages: messages, readUntil: nil, unreadCount: 2, currentUserID: "me"),
            "m007", "水位未知时按未读数倒数"
        )
        XCTAssertNil(V4ChatTimeline.firstUnreadID(messages: messages, readUntil: nil, unreadCount: 0, currentUserID: "me"))
    }

    // MARK: 会话列表（FR-024/FR-025）

    private func makeList(_ chats: [ChatSummary]) throws -> ChatListController {
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let list = ChatListController(api: MockChatDetailAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db))
        for chat in chats { try list.upsertChatSummary(chat) }
        return list
    }

    func testTabUnreadTotalExcludesMutedChatsButRowsKeepTheirCounts() throws {
        let list = try makeList([
            ChatSummary(roomID: "a", displayName: "A", unreadCount: 3),
            ChatSummary(roomID: "b", displayName: "B", unreadCount: 5, isMuted: true),
            ChatSummary(roomID: "c", displayName: "C", unreadCount: 2, notificationSettings: ChatNotificationMode.muted.wireValue),
            ChatSummary(roomID: "d", displayName: "D", unreadCount: 4, notificationSettings: ChatNotificationMode.mentionsOnly.wireValue),
        ])
        XCTAssertEqual(list.unreadTotal, 7, "静音会话不计入 Tab 角标；仅@ 会话照常计入")
        XCTAssertEqual(list.chats.first { $0.roomID == "b" }?.unreadCount, 5, "会话行未读数照常显示")
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: list.unreadTotal, pendingFriendRequests: 0, pendingGroupInvitations: 0)[.chats], 7)
    }

    func testOwnReadCountOverridesUnreadClearsMarkedAndAdvancesBaseline() throws {
        let latest = msg(10)
        let list = try makeList([
            ChatSummary(roomID: "r1", displayName: "R", unreadCount: 9, lastMessageID: latest.id, lastMessageAt: latest.timestamp, markedUnread: true),
        ])
        let needsResync = try list.applyOwnReadCount(roomID: "r1", unreadCount: 2, readUntil: base.addingTimeInterval(8))
        XCTAssertEqual(list.chats.first?.unreadCount, 2, "带 unread_count 时直接覆盖，不清零")
        XCTAssertEqual(list.chats.first?.markedUnread, false)
        XCTAssertTrue(needsResync, "列表末条晚于水位：R8 需要再拉一次会话列表")

        // 补发的早于水位的消息不再计未读；晚于列表末条的新消息照常 +1。
        try list.applyIncomingMessage(msg(7, id: "replayed"), currentUserID: "me")
        XCTAssertEqual(list.chats.first?.unreadCount, 2)
        try list.applyIncomingMessage(msg(11), currentUserID: "me")
        XCTAssertEqual(list.chats.first?.unreadCount, 3)

        let caughtUp = try list.applyOwnReadCount(roomID: "r1", unreadCount: 0, readUntil: base.addingTimeInterval(11))
        XCTAssertFalse(caughtUp)
        XCTAssertEqual(list.chats.first?.unreadCount, 0)
        XCTAssertFalse(try list.applyOwnReadCount(roomID: "missing", unreadCount: 1, readUntil: base))
    }

    func testLocalReadEstimateOnlyDecreasesUnread() throws {
        let list = try makeList([ChatSummary(roomID: "r1", displayName: "R", unreadCount: 3, markedUnread: true)])
        try list.applyLocalReadEstimate(roomID: "r1", readMessage: msg(5), remaining: 7)
        XCTAssertEqual(list.chats.first?.unreadCount, 3, "本机估计不升未读")
        XCTAssertEqual(list.chats.first?.markedUnread, false)
        try list.applyLocalReadEstimate(roomID: "r1", readMessage: msg(6), remaining: 1)
        XCTAssertEqual(list.chats.first?.unreadCount, 1)
        try list.applyLocalReadEstimate(roomID: "r1", readMessage: msg(7), remaining: nil)
        XCTAssertEqual(list.chats.first?.unreadCount, 1, "数不准（跳转上下文）时不改未读")
    }

    // MARK: 撤回已读通知（FR-024）

    func testRetractionRemovesOnlyReadPartOfRoomNotifications() {
        let delivered = [
            DeliveredChatNotification(identifier: "n1", roomID: "r1", messageID: "m001", deliveredAt: base.addingTimeInterval(100)),
            DeliveredChatNotification(identifier: "n2", roomID: "r1", messageID: "m009", deliveredAt: base.addingTimeInterval(100)),
            DeliveredChatNotification(identifier: "n3", roomID: "r1", messageID: "unknown-old", deliveredAt: base.addingTimeInterval(-100)),
            DeliveredChatNotification(identifier: "n4", roomID: "r1", messageID: "unknown-new", deliveredAt: base.addingTimeInterval(9)),
            DeliveredChatNotification(identifier: "n5", roomID: "r2", messageID: "m001", deliveredAt: base),
        ]
        let times = ["m001": base.addingTimeInterval(1), "m009": base.addingTimeInterval(9)]
        XCTAssertEqual(
            ChatNotificationRetraction.identifiers(delivered: delivered, roomID: "r1", readUntil: base.addingTimeInterval(5), unreadCount: 2, messageTimes: times),
            ["n1", "n3"], "按消息时间（已知）或送达时间（未知）撤回水位之前的；其它会话不动"
        )
        XCTAssertEqual(
            ChatNotificationRetraction.identifiers(delivered: delivered, roomID: "r1", readUntil: base.addingTimeInterval(5), unreadCount: nil, messageTimes: times),
            ["n1", "n3"], "本机估计（未读未知）：只按水位撤回，不撤全部"
        )
        XCTAssertEqual(
            ChatNotificationRetraction.identifiers(delivered: delivered, roomID: "r1", readUntil: nil, unreadCount: 0, messageTimes: [:]),
            ["n1", "n2", "n3", "n4"], "未读为 0：撤回该会话全部"
        )
        XCTAssertEqual(
            ChatNotificationRetraction.identifiers(delivered: delivered, roomID: "r1", readUntil: nil, unreadCount: 2, messageTimes: times),
            [], "没有水位又有未读：不撤回"
        )
        let fromUserInfo = DeliveredChatNotification(identifier: "x", userInfo: ["room_id": "r1", "message_id": "m1", "aps": [:]], deliveredAt: base)
        XCTAssertEqual(fromUserInfo.roomID, "r1")
        XCTAssertEqual(fromUserInfo.messageID, "m1")
    }

    // MARK: 详情控制器

    func testGateStopsAutomaticReportsAndViewportReportCallsServer() async throws {
        let messages = [msg(1), msg(2), msg(3, sender: "me"), msg(4)]
        let api = MockChatDetailAPIService(messages: messages)
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let controller = ChatDetailController(api: api, messageCacheStore: GRDBMessageCacheStore(database: db))
        controller.readReportGate = { _, _ in false }
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "me")
        var calls = await api.calls
        XCTAssertFalse(calls.contains { if case .markRead = $0 { return true } else { return false } }, "iOS 进入会话不再自动标已读")

        XCTAssertEqual(controller.remainingUnread(after: messages[1], currentUserID: "me"), 1, "读到 m002 后本机还剩 m004")
        try await controller.reportViewportRead(messages[1], token: "t")
        calls = await api.calls
        XCTAssertTrue(calls.contains(.markRead(roomID: "r1", messageID: "m002", token: "t")))

        controller.leaveRoom()
        try await controller.reportViewportRead(messages[3], token: "t")
        calls = await api.calls
        XCTAssertFalse(calls.contains(.markRead(roomID: "r1", messageID: "m004", token: "t")), "离开会话后不再上报")
    }

    // MARK: 独立复核修复

    /// #1：打开「标为未读」且没有未读消息的会话时单独取消标记；有未读时不处理；失败回滚。
    func testOpenMarkedUnreadChatWithoutUnreadClearsMarkOnly() async throws {
        let v4 = V4StubAPI()
        let db = try RedCodeDatabase.makeDatabase(inMemory: true)
        let list = ChatListController(api: MockChatDetailAPIService(), cacheStore: GRDBChatSummaryCacheStore(database: db), v4API: v4)
        try list.upsertChatSummary(ChatSummary(roomID: "marked", displayName: "M", unreadCount: 0, markedUnread: true))
        try list.upsertChatSummary(ChatSummary(roomID: "unread", displayName: "U", unreadCount: 2, markedUnread: true))
        try list.upsertChatSummary(ChatSummary(roomID: "plain", displayName: "P", unreadCount: 0))

        let cleared = try await list.clearMarkedUnreadOnOpen(roomID: "marked", token: "t")
        XCTAssertTrue(cleared)
        XCTAssertEqual(list.chats.first { $0.roomID == "marked" }?.markedUnread, false)
        let skippedUnread = try await list.clearMarkedUnreadOnOpen(roomID: "unread", token: "t")
        XCTAssertFalse(skippedUnread, "有未读：由视口上报顺带清除，不能把未读一并清零")
        XCTAssertEqual(list.chats.first { $0.roomID == "unread" }?.markedUnread, true)
        XCTAssertEqual(list.chats.first { $0.roomID == "unread" }?.unreadCount, 2)
        let skippedPlain = try await list.clearMarkedUnreadOnOpen(roomID: "plain", token: "t")
        XCTAssertFalse(skippedPlain)
        let calls = await v4.markedCalls
        XCTAssertEqual(calls, [V4StubAPI.Marked(roomID: "marked", marked: false)])

        // 失败：回滚标记并抛出，下次打开再试。
        try list.upsertChatSummary(ChatSummary(roomID: "marked", displayName: "M", unreadCount: 0, markedUnread: true))
        await v4.setMarkedError(NetworkFailure(kind: .server, message: "boom", statusCode: 500))
        do {
            try await list.clearMarkedUnreadOnOpen(roomID: "marked", token: "t")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(list.chats.first { $0.roomID == "marked" }?.markedUnread, true, "失败回滚")
        await v4.setMarkedError(nil)
        let retried = try await list.clearMarkedUnreadOnOpen(roomID: "marked", token: "t")
        XCTAssertTrue(retried)
        XCTAssertEqual(list.chats.first { $0.roomID == "marked" }?.markedUnread, false)
    }

    /// #2：已知有未读时，首屏定位完成前不先滚到底部（末尾未读行会被记为可见）。
    func testNoScrollToLatestBeforeUnreadAnchorWhenUnreadKnown() {
        XCTAssertFalse(ChatViewportReadState.mayScrollToLatestBeforeAnchor(anchorResolved: false, knownUnread: 3))
        XCTAssertTrue(ChatViewportReadState.mayScrollToLatestBeforeAnchor(anchorResolved: false, knownUnread: 0), "没有未读：缓存阶段照常先到底部")
        XCTAssertTrue(ChatViewportReadState.mayScrollToLatestBeforeAnchor(anchorResolved: true, knownUnread: 3), "定位完成后照常跟随")
    }

    /// #3：sheet / fullScreenCover 盖住会话页时不上报，收起后按视口补报。
    func testModalCoverHidesPageAndSuppressesReports() async {
        XCTAssertTrue(ChatViewportReadState.isPageVisible(tabSelected: true, watermarkReady: true, coveredByModal: false))
        XCTAssertFalse(ChatViewportReadState.isPageVisible(tabSelected: true, watermarkReady: true, coveredByModal: true))
        XCTAssertFalse(ChatViewportReadState.isPageVisible(tabSelected: false, watermarkReady: true, coveredByModal: false))
        XCTAssertFalse(ChatViewportReadState.isPageVisible(tabSelected: true, watermarkReady: false, coveredByModal: false))

        let messages = (1...3).map { msg($0) }
        let recorder = Recorder()
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        reporter.setAppActive(true)
        reporter.setPositionSettled(true)
        reporter.setPageVisible(ChatViewportReadState.isPageVisible(tabSelected: true, watermarkReady: true, coveredByModal: true))
        reporter.rowAppeared("m003")
        await drain(reporter)
        XCTAssertTrue(recorder.reported.isEmpty, "被相册 / 相机等盖住时不标已读")
        reporter.setPageVisible(ChatViewportReadState.isPageVisible(tabSelected: true, watermarkReady: true, coveredByModal: false))
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m003"])
    }

    /// #4：本人 `message_read` 乱序——更旧水位的计数不覆盖更新水位之后的计数；本机上报也算已应用的水位。
    func testOutOfOrderOwnReadDoesNotOverrideNewerCount() throws {
        let latest = msg(10)
        let list = try makeList([
            ChatSummary(roomID: "r1", displayName: "R", unreadCount: 9, lastMessageID: latest.id, lastMessageAt: latest.timestamp),
        ])
        try list.applyOwnReadCount(roomID: "r1", unreadCount: 2, readUntil: base.addingTimeInterval(8))
        XCTAssertEqual(list.chats.first?.unreadCount, 2)
        let stale = try list.applyOwnReadCount(roomID: "r1", unreadCount: 5, readUntil: base.addingTimeInterval(5))
        XCTAssertFalse(stale)
        XCTAssertEqual(list.chats.first?.unreadCount, 2, "m5 的事件晚到：不覆盖成 5")
        try list.applyOwnReadCount(roomID: "r1", unreadCount: 1, readUntil: base.addingTimeInterval(9))
        XCTAssertEqual(list.chats.first?.unreadCount, 1, "更新的水位照常覆盖")

        // 本机上报到 m009 后，服务端对更早水位（m006）的事件晚到。
        let other = try makeList([ChatSummary(roomID: "r1", displayName: "R", unreadCount: 4)])
        try other.applyLocalReadEstimate(roomID: "r1", readMessage: msg(9), remaining: 1)
        try other.applyOwnReadCount(roomID: "r1", unreadCount: 4, readUntil: base.addingTimeInterval(6))
        XCTAssertEqual(other.chats.first?.unreadCount, 1)
        try other.applyOwnReadCount(roomID: "r1", unreadCount: 0, readUntil: base.addingTimeInterval(9))
        XCTAssertEqual(other.chats.first?.unreadCount, 0, "同一条消息的服务端事件（水位同一时刻）照常覆盖")
    }

    /// #6：消息时间未知时按送达时间判断要留时钟偏差容差，本机时钟慢时不误撤水位之后的通知。
    func testRetractionByDeliveryTimeToleratesClockSkew() {
        let readUntil = base.addingTimeInterval(100)
        let delivered = [
            DeliveredChatNotification(identifier: "skewed", roomID: "r1", messageID: "x1", deliveredAt: base.addingTimeInterval(95)),
            DeliveredChatNotification(identifier: "old", roomID: "r1", messageID: "x2", deliveredAt: base.addingTimeInterval(60)),
        ]
        XCTAssertEqual(
            ChatNotificationRetraction.identifiers(delivered: delivered, roomID: "r1", readUntil: readUntil, unreadCount: 1, messageTimes: [:]),
            ["old"]
        )
    }

    /// #8：列表未读仍是 0 但服务端水位在场时用服务端水位，enterRoom 拿到的新消息之后照常上报。
    func testInitialWatermarkPrefersServerReadPositionEvenWhenUnreadIsZero() {
        let messages = (1...5).map { msg($0) }
        let watermark = ChatViewportReadState.initialWatermark(
            messages: messages, lastReadMessageID: "m003", lastReadAt: base.addingTimeInterval(3), unreadCount: 0
        )
        XCTAssertEqual(watermark?.date, base.addingTimeInterval(3), "不直接取最新 m005")
        XCTAssertEqual(
            ChatViewportReadState.initialWatermark(messages: messages, lastReadMessageID: "m004", lastReadAt: nil, unreadCount: 0)?.key.id,
            "m004"
        )
        var state = readyState(visible: ["m005"])
        state.acknowledge(watermark!.key)
        XCTAssertEqual(state.target(in: messages, currentUserID: "me")?.id, "m005", "WS 事件未处理时到达的 m005 仍会上报")
    }

    /// #9：401 退避重试；未登录不发请求、不重试、不记已读，之后照常上报。
    func testUnauthorizedRetriesAndMissingSessionIsSkipped() async {
        XCTAssertEqual(ChatViewportReadOutcome.classify(NetworkFailure(kind: .unauthorized, message: "", statusCode: 401)), .failed)
        XCTAssertEqual(ChatViewportReadOutcome.classify(ChatViewportReadSkipped()), .skipped)

        let messages = [msg(1), msg(2)]
        let recorder = Recorder()
        recorder.errors = [ChatViewportReadSkipped()]
        let reporter = makeReporter(messages: { messages }, recorder: recorder)
        makeReady(reporter)
        reporter.rowAppeared("m001")
        await drain(reporter)
        XCTAssertTrue(recorder.reported.isEmpty)
        XCTAssertEqual(recorder.sleeps, [0.4], "未登录：不进退避循环")
        XCTAssertNil(reporter.acknowledgedWatermark, "没发请求不算已读")
        reporter.rowAppeared("m002")
        await drain(reporter)
        XCTAssertEqual(recorder.reported, ["m002"], "之后视口变化照常上报")

        let retry = Recorder()
        retry.errors = [NetworkFailure(kind: .unauthorized, message: "", statusCode: 401)]
        let again = makeReporter(messages: { messages }, recorder: retry)
        makeReady(again)
        again.rowAppeared("m002")
        await drain(again)
        XCTAssertEqual(retry.reported, ["m002"], "401（令牌刷新后）退避重试")
        XCTAssertEqual(retry.sleeps, [0.4, 1])
    }

    /// #10：enterRoom 期间已离开会话（`.task` 取消、reset）时，初始水位与可见性不再生效。
    func testWatermarkReadyIgnoredAfterLeavingRoom() {
        let reporter = ChatViewportReadReporter(sleep: { _ in })
        reporter.configure(currentUserID: "me", initialWatermark: nil, messages: { [] }) { _ in }
        let session = reporter.session
        reporter.reset()
        XCTAssertFalse(reporter.watermarkReady(ChatViewportReadWatermark(readUntil: base), session: session))
        XCTAssertNil(reporter.acknowledgedWatermark)

        reporter.configure(currentUserID: "me", initialWatermark: nil, messages: { [] }) { _ in }
        XCTAssertFalse(reporter.watermarkReady(nil, session: session), "重新进入会话后旧代次作废")
        XCTAssertTrue(reporter.watermarkReady(ChatViewportReadWatermark(readUntil: base), session: reporter.session))
        XCTAssertEqual(reporter.acknowledgedWatermark?.date, base)
    }

    func testLocalReadEstimateAdvancesReadPositionEvenWhenUnreadIsZeroSoNewMessageAnchorsCorrectly() throws {
        let messages = (1...11).map { msg($0) }
        let staleSnapshot = ChatSummary(
            roomID: "r1",
            displayName: "Orange 88662",
            roomType: .group,
            unreadCount: 0,
            lastReadMessageID: "m001",
            lastReadAt: base.addingTimeInterval(1),
            lastMessageID: "m010",
            lastMessageAt: base.addingTimeInterval(10),
            markedUnread: false
        )
        let list = try makeList([staleSnapshot])

        try list.applyLocalReadEstimate(roomID: "r1", readMessage: messages[9], remaining: 0)
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m010")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(10))

        try list.applyIncomingMessage(messages[10], currentUserID: "me")
        let live = try XCTUnwrap(list.chats.first)
        XCTAssertEqual(live.unreadCount, 1)

        let merged = ChatSummary.latestReadPosition(
            (staleSnapshot.lastReadMessageID, staleSnapshot.lastReadAt),
            (live.lastReadMessageID, live.lastReadAt)
        )
        XCTAssertEqual(merged.id, "m010")
        XCTAssertEqual(merged.at, base.addingTimeInterval(10))
        XCTAssertEqual(
            V4ChatTimeline.unreadAnchorID(
                messages: messages,
                lastReadMessageID: merged.id,
                lastReadAt: merged.at,
                unreadCount: live.unreadCount,
                currentUserID: "me"
            ),
            "m011",
            "新来 1 条消息时未读分隔线必须落在新消息前，而不是几天前的 m002"
        )
    }

    func testApplyOwnReadCountAndLocalReadEstimateNeverRegressLastReadPosition() throws {
        let list = try makeList([
            ChatSummary(
                roomID: "r1",
                displayName: "R",
                unreadCount: 2,
                lastReadMessageID: "m010",
                lastReadAt: base.addingTimeInterval(10),
                lastMessageID: "m015",
                lastMessageAt: base.addingTimeInterval(15)
            ),
        ])

        let stale = try list.applyOwnReadCount(
            roomID: "r1", unreadCount: 5, readUntil: base.addingTimeInterval(5), messageID: "m005"
        )
        XCTAssertFalse(stale)
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m010")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(10))

        try list.applyOwnReadCount(
            roomID: "r1", unreadCount: 2, readUntil: base.addingTimeInterval(10), messageID: "m002"
        )
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m010", "同一水位时间不接受可能更旧的 WS messageID 覆写")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(10))

        try list.applyOwnReadCount(
            roomID: "r1", unreadCount: 1, readUntil: base.addingTimeInterval(12), messageID: "m010"
        )
        XCTAssertNil(list.chats.first?.lastReadMessageID, "水位严格前进但 WS messageID 仍是旧 ID 时清空旧 ID，避免锚点优先命中旧消息")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(12))

        try list.applyOwnReadCount(
            roomID: "r1", unreadCount: 0, readUntil: base.addingTimeInterval(15), messageID: "m015"
        )
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m015")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(15))

        try list.applyLocalReadEstimate(roomID: "r1", readMessage: msg(8), remaining: 0)
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m015")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(15))
    }

    func testMarkReadApplyMessageReadAndApplyAllReadAdvanceLastReadPosition() throws {
        let initial = ChatSummary(
            roomID: "r1",
            displayName: "R",
            unreadCount: 3,
            lastReadMessageID: "m001",
            lastReadAt: base.addingTimeInterval(1),
            lastMessageID: "m010",
            lastMessageAt: base.addingTimeInterval(10)
        )
        let list = try makeList([initial])
        try list.applyMessageRead(roomID: "r1", readerID: "me", currentUserID: "me")
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m010")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(10))

        let list2 = try makeList([initial])
        try list2.applyMarkedUnreadUpdate(roomIDs: [], marked: false, readAll: true)
        XCTAssertEqual(list2.chats.first?.lastReadMessageID, "m010")
        XCTAssertEqual(list2.chats.first?.lastReadAt, base.addingTimeInterval(10))
    }

    func testResolveUnreadAnchorWaitsForRoomIDAndSyncCompletion() {
        XCTAssertFalse(
            ChatViewportReadState.canResolveUnreadAnchor(
                alreadyResolved: false, roomID: "", isLoading: false, isSyncing: false,
                hasMessages: true, isViewingContext: false
            ),
            "primeFromCache 阶段 roomID 为空时不能锁死锚点"
        )
        XCTAssertFalse(
            ChatViewportReadState.canResolveUnreadAnchor(
                alreadyResolved: false, roomID: "r1", isLoading: false, isSyncing: true,
                hasMessages: true, isViewingContext: false
            ),
            "后台远端同步进行中不能锁死锚点"
        )
        XCTAssertFalse(
            ChatViewportReadState.canResolveUnreadAnchor(
                alreadyResolved: false, roomID: "r1", isLoading: true, isSyncing: false,
                hasMessages: true, isViewingContext: false
            )
        )
        XCTAssertTrue(
            ChatViewportReadState.canResolveUnreadAnchor(
                alreadyResolved: false, roomID: "r1", isLoading: false, isSyncing: false,
                hasMessages: true, isViewingContext: false
            )
        )
        XCTAssertFalse(
            ChatViewportReadState.canResolveUnreadAnchor(
                alreadyResolved: true, roomID: "r1", isLoading: false, isSyncing: false,
                hasMessages: true, isViewingContext: false
            )
        )
    }

    func testMarkChatReadAdvancesLastReadAndRollsBackOnFailure() async throws {
        let v4 = V4StubAPI()
        let initial = ChatSummary(
            roomID: "r1",
            displayName: "R",
            unreadCount: 2,
            lastReadMessageID: "m001",
            lastReadAt: base.addingTimeInterval(1),
            lastMessageID: "m010",
            lastMessageAt: base.addingTimeInterval(10)
        )
        let cache = GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let list = ChatListController(api: MockChatDetailAPIService(), cacheStore: cache, v4API: v4)
        try list.upsertChatSummary(initial)
        await v4.setMarkedError(NetworkFailure(kind: .server, message: "boom", statusCode: 500))
        // 有未读时走 api.markMessagesAsRead（MockChatDetailAPIService 成功）：推进到最新。
        try await list.markChatRead(roomID: "r1", token: "t")
        XCTAssertEqual(list.chats.first?.lastReadMessageID, "m010")
        XCTAssertEqual(list.chats.first?.lastReadAt, base.addingTimeInterval(10))

        // 仅手动标为未读且无未读时走 v4.setMarkedUnread，失败应回滚原已读位置。
        try list.upsertChatSummary(ChatSummary(
            roomID: "r2",
            displayName: "R2",
            unreadCount: 0,
            lastReadMessageID: "m001",
            lastReadAt: base.addingTimeInterval(1),
            lastMessageID: "m005",
            lastMessageAt: base.addingTimeInterval(5),
            markedUnread: true
        ))
        do {
            try await list.markChatRead(roomID: "r2", token: "t")
            XCTFail("应抛错")
        } catch {}
        let r2 = try XCTUnwrap(list.chats.first { $0.roomID == "r2" })
        XCTAssertEqual(r2.lastReadMessageID, "m001")
        XCTAssertEqual(r2.lastReadAt, base.addingTimeInterval(1))
        XCTAssertTrue(r2.markedUnread)
    }
}
