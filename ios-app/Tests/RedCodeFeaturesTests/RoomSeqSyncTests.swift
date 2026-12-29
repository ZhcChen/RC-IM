import XCTest
import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 017 T019：房间序号同步——缺口检测、乱序窗口、单飞、退避、积压阈值与缺口边界、上滑补回、旧服务端回退、
/// `authed` / 前台 / 推送唤醒 / 会话列表 `latest_seq` 触发的追平。
@MainActor
final class RoomSeqSyncTests: XCTestCase {
    private let room = "r1"
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    private func seqMessage(_ n: Int, seq: Int64? = nil, room: String? = nil) -> ChatMessage {
        ChatMessage(id: String(format: "m%04d", n), roomID: room ?? self.room, senderID: "peer", senderName: "peer",
                    content: "msg \(n)", status: .sent, timestamp: base.addingTimeInterval(Double(n)), roomSeq: seq ?? Int64(n))
    }

    private func makeStore() throws -> (GRDBMessageCacheStore, RedCodeDatabase) {
        let database = try RedCodeDatabase.makeDatabase(inMemory: true)
        return (GRDBMessageCacheStore(database: database), database)
    }

    /// 立即返回的等待：记录每次请求的秒数。
    private final class Sleeps: @unchecked Sendable {
        private let lock = NSLock()
        private var values: [TimeInterval] = []
        var all: [TimeInterval] { lock.withLock { values } }
        func record(_ seconds: TimeInterval) { lock.withLock { values.append(seconds) } }
    }

    private func makeController(_ server: SeqFakeServer, store: GRDBMessageCacheStore, sleeps: Sleeps = Sleeps()) -> ChatDetailController {
        let controller = ChatDetailController(api: server, messageCacheStore: store)
        controller.seqSleep = { seconds in sleeps.record(seconds) }
        return controller
    }

    // MARK: 取值（三端一致）

    func testPolicyValuesMatchPlanAndDesktop() {
        XCTAssertEqual(RoomSeqSyncPolicy.gapWait, 0.8, accuracy: 0.0001)
        XCTAssertEqual(RoomSeqSyncPolicy.backoff, [1, 2, 5, 10])
        XCTAssertEqual(RoomSeqSyncPolicy.backlogThreshold, 500)
        XCTAssertEqual(RoomSeqSyncPolicy.syncPageSize, 100)
        XCTAssertEqual(RoomSeqSyncPolicy.maxPages, 10)
    }

    // MARK: RoomSeqBook（纯状态）

    func testBookClassifiesLiveFramesAndAbsorbsOutOfOrder() throws {
        let (store, _) = try makeStore()
        let book = RoomSeqBook(store: store)
        XCTAssertEqual(book.observeLive(roomID: room, seq: 5), .unsequenced, "未建立状态的房间不检测")
        book.seed(roomID: room, syncedSeq: 10)
        XCTAssertEqual(book.observeLive(roomID: room, seq: nil), .unsequenced, "无序号帧（旧服务端）不检测")
        XCTAssertEqual(book.observeLive(roomID: room, seq: 10), .duplicate)
        XCTAssertEqual(book.observeLive(roomID: room, seq: 3), .duplicate)
        XCTAssertEqual(book.observeLive(roomID: room, seq: 11), .advanced)
        XCTAssertEqual(book.syncedSeq(roomID: room), 11)
        // 13 先到：跳号；12 补到后一并吸收。
        XCTAssertEqual(book.observeLive(roomID: room, seq: 13), .gap)
        XCTAssertTrue(book.hasPendingGap(roomID: room))
        XCTAssertEqual(book.syncedSeq(roomID: room), 11)
        XCTAssertEqual(book.observeLive(roomID: room, seq: 12), .advanced)
        XCTAssertEqual(book.syncedSeq(roomID: room), 13)
        XCTAssertFalse(book.hasPendingGap(roomID: room))
        XCTAssertEqual(book.state(roomID: room)?.latestSeq, 13)
    }

    func testBookAdvanceThroughHiddenSeqsAndPersistsAcrossInstances() throws {
        let (store, _) = try makeStore()
        let book = RoomSeqBook(store: store)
        book.seed(roomID: room, syncedSeq: 5)
        book.noteLatest(roomID: room, latestSeq: 20)
        XCTAssertTrue(book.isBehind(roomID: room))
        book.advance(roomID: room, throughSeq: 20, latestSeq: 20)
        XCTAssertFalse(book.isBehind(roomID: room), "through_seq 覆盖合法空号后不再落后")
        // 新实例（重启后）从本地库读回。
        let reopened = RoomSeqBook(store: store)
        XCTAssertEqual(reopened.state(roomID: room), RoomSyncState(roomID: room, syncedSeq: 20, latestSeq: 20))
    }

    func testBookBacklogGapShrinksAndClears() throws {
        let (store, _) = try makeStore()
        let book = RoomSeqBook(store: store)
        book.seed(roomID: room, syncedSeq: 10)
        book.recordBacklog(roomID: room, newSyncedSeq: 700, gapFrom: 10, gapTo: 651, latestSeq: 700)
        XCTAssertEqual(book.state(roomID: room)?.gapFromSeq, 10)
        XCTAssertEqual(book.state(roomID: room)?.gapToSeq, 651)
        XCTAssertEqual(RoomSeqBook(store: store).state(roomID: room)?.hasGap, true, "缺口边界持久化")
        book.shrinkGap(roomID: room, fromSeq: 300)
        XCTAssertEqual(book.state(roomID: room)?.gapFromSeq, 300)
        book.shrinkGap(roomID: room, fromSeq: 650)
        XCTAssertEqual(book.state(roomID: room)?.hasGap, false)
        // 再次积压时与未补回的旧缺口合并为一段（保留更早的起点）。
        book.recordBacklog(roomID: room, newSyncedSeq: 1500, gapFrom: 700, gapTo: 1451, latestSeq: 1500)
        book.recordBacklog(roomID: room, newSyncedSeq: 2300, gapFrom: 1500, gapTo: 2251, latestSeq: 2300)
        XCTAssertEqual(book.state(roomID: room)?.gapFromSeq, 700)
        XCTAssertEqual(book.state(roomID: room)?.gapToSeq, 2251)
    }

    func testBookBackoffTableAndStopAfterMaxRetries() throws {
        let (store, _) = try makeStore()
        let book = RoomSeqBook(store: store)
        XCTAssertEqual((0 ..< 5).map { _ in book.recordFailure(roomID: room) }, [1, 2, 5, 10, nil])
        book.recordSuccess(roomID: room)
        XCTAssertEqual(book.recordFailure(roomID: room), 1, "成功后退避归零")
    }

    // MARK: 进入房间

    func testFirstOpenSeedsSyncedSeqFromLatestPageWithoutSyncCall() async throws {
        let server = SeqFakeServer(visible: 1 ... 80)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 80, "首次打开以最新一页最大序号为连续已同步序号")
        XCTAssertEqual(server.syncCalls, [], "首次打开不额外 sync")
        XCTAssertEqual(controller.messages.count, 50)
        XCTAssertEqual(try store.loadMessages(roomID: room).last?.roomSeq, 80, "序号随消息写入本地库")
        XCTAssertEqual(try store.maxRoomSeq(roomID: room), 80)
        XCTAssertEqual(try store.loadRoomSyncState(roomID: room)?.syncedSeq, 80)
    }

    func testReopenCatchesUpBySeqFromSyncedSeqNotFromSinceID() async throws {
        let server = SeqFakeServer(visible: 1 ... 60)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(61 ... 90)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.syncCalls, [60], "按本地连续已同步序号追平")
        XCTAssertTrue(server.loads.allSatisfy { $0.since == nil })
        XCTAssertEqual(second.seqBook.syncedSeq(roomID: room), 90)
        XCTAssertEqual(second.messages.last?.roomSeq, 90)
        XCTAssertEqual(try store.loadMessages(roomID: room).last?.id, "m0090")
    }

    func testHiddenSeqsAdvanceThroughSeqWithoutRefetching() async throws {
        // 61~70 是本人不可见的合法空号（撤回 / 入群前）：sync 不返回它们，但 through_seq 覆盖。
        let server = SeqFakeServer(visible: 1 ... 60, hidden: 61 ... 70)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        controller.seqBook.noteLatest(roomID: room, latestSeq: 70)
        server.setLatest(70)
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(result, .synced(applied: 0))
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 70)
        XCTAssertEqual(server.syncCalls, [60])
        _ = await controller.syncBySeq(token: "t")
        XCTAssertEqual(server.syncCalls, [60, 70], "已推进到 70，不再反复补拉 61~70")
    }

    // MARK: 实时跳号、乱序窗口、单飞

    func testLiveGapWaitsWindowThenSyncsOnce() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 53)
        // 53 先到（51、52 还在路上）：先显示，等 800 ms 后补拉。
        let live = seqMessage(53)
        XCTAssertEqual(controller.seqBook.observeLive(roomID: room, seq: 53), .gap)
        try controller.applyIncomingMessage(live)
        XCTAssertTrue(controller.messages.contains { $0.id == "m0053" }, "跳号的这条先显示，不阻塞")
        controller.noteSequenceGap(token: "t")
        controller.noteSequenceGap(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [0.8], "同一时刻只排一个等待")
        XCTAssertEqual(server.syncCalls, [50], "补拉一次，起点是连续已同步序号")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 53)
        XCTAssertEqual(controller.messages.suffix(4).map(\.id), ["m0050", "m0051", "m0052", "m0053"])
        XCTAssertEqual(controller.messages.filter { $0.id == "m0053" }.count, 1, "按 id 去重")
    }

    func testGapClosedWithinWindowSkipsSync() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        let book = controller.seqBook
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        controller.seqSleep = { _ in
            // 乱序窗口内缺的 51、52 到了。
            _ = book.observeLive(roomID: "r1", seq: 51)
            _ = book.observeLive(roomID: "r1", seq: 52)
        }
        XCTAssertEqual(book.observeLive(roomID: room, seq: 53), .gap)
        controller.noteSequenceGap(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(server.syncCalls, [], "窗口内补齐就不发 sync")
        XCTAssertEqual(book.syncedSeq(roomID: room), 53)
    }

    func testSingleFlightCoalescesConcurrentSyncs() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.syncDelayNanoseconds = 80_000_000
        async let first = controller.syncBySeq(token: "t", reason: "a")
        try await Task.sleep(nanoseconds: 20_000_000)
        let second = await controller.syncBySeq(token: "t", reason: "b")
        XCTAssertEqual(second, .coalesced)
        _ = await first
        XCTAssertEqual(server.maxConcurrentSyncs, 1, "同一房间同一时刻只有一个补拉")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 60)
        XCTAssertEqual(server.syncCalls, [50, 60], "并入的那次在首次结束后只补一次（空页）")
    }

    func testMultiPageSyncFollowsHasMore() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 330)
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(server.syncCalls, [50, 150, 250], "页大小 100：50→150→250（through_seq 330 时 has_more 为 false）")
        XCTAssertEqual(result, .synced(applied: 280))
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 330)
    }

    // MARK: 失败退避

    func testFailureBacksOffThenRecovers() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 55)
        server.syncFailures = 2
        let first = await controller.syncBySeq(token: "t")
        XCTAssertEqual(first, .failed)
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [1, 2], "失败按 1 / 2 s 退避，第 3 次成功")
        XCTAssertEqual(server.syncCalls, [50, 50, 50])
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 55)
        XCTAssertEqual(controller.seqBook.failureCount(roomID: room), 0)
    }

    func testPersistentFailureStopsAfterFourRetriesWithBackoffTable() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 55)
        server.syncFailures = 100
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10], "1 / 2 / 5 / 10 s 后停止自动重试，等下一次触发")
        XCTAssertEqual(server.syncCalls.count, 5)
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50, "失败不推进")
        XCTAssertEqual(controller.messages.last?.id, "m0050")
    }

    // MARK: 积压阈值与缺口边界

    func testBacklogOverThresholdLoadsLatestPageAndRecordsGapThenScrollFillsIt() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        controller.leaveRoom()
        server.appendVisible(31 ... 700)  // 积压 670 > 500
        let second = self.makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.syncCalls, [30], "只探一页（读到 latest_seq 超阈值）就改为最新一页，不逐页追平")
        XCTAssertEqual(second.messages.first?.roomSeq, 651)
        XCTAssertEqual(second.messages.last?.roomSeq, 700)
        XCTAssertEqual(second.messages.count, 50)
        let state = try XCTUnwrap(second.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 700)
        XCTAssertEqual(state.gapFromSeq, 30)
        XCTAssertEqual(state.gapToSeq, 651)
        XCTAssertEqual(second.olderHistoryState, .more)
        XCTAssertEqual(try store.loadMessages(roomID: room).map(\.roomSeq).first, 651, "缓存只留最新一页，旧缓存不与最新页隔着空洞")

        // 上滑：before_id 逐页补回；缺口没补完前一直是 .more。
        var pages = 0
        while second.olderHistoryState == .more, pages < 30 {
            _ = await second.loadOlderMessages(token: "t")
            pages += 1
            if second.seqBook.state(roomID: room)?.hasGap == true { XCTAssertEqual(second.olderHistoryState, .more) }
        }
        XCTAssertEqual(second.seqBook.state(roomID: room)?.hasGap, false, "补回到边界后清除缺口")
        XCTAssertEqual(second.displayedMessages.first?.id, "m0001")
        XCTAssertEqual(second.displayedMessages.count, 700)
        XCTAssertEqual(second.displayedMessages.compactMap(\.roomSeq), Array(1 ... 700).map(Int64.init), "序号连续、顺序一致")
        XCTAssertEqual(second.olderHistoryState, .exhausted)
    }

    func testGapIsNotMistakenForReachingTheStartWhenBeforeIDPageIsShort() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true  // before_id 这一页为空（不满页）
        let added = await second.loadOlderMessages(token: "t")
        XCTAssertNotNil(added)
        XCTAssertNotEqual(second.olderHistoryState, .exhausted, "缺口还在：不能判定没有更早消息")
        XCTAssertEqual(server.syncCalls, [30, 30], "before_id 没拿到时按序号 sync(after_seq = 缺口起点) 补缺口")
        XCTAssertTrue(second.olderMessages.contains { $0.roomSeq == 31 })
    }

    // MARK: 旧服务端 / 无序号回退

    func testOldServerWithoutSyncFallsBackToLegacyAndStopsAsking() async throws {
        let server = SeqFakeServer(visible: 1 ... 60)
        server.syncUnsupported = true
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(61 ... 70)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(server.syncCalls, [60], "探测到 404 一次后不再请求")
        XCTAssertTrue(second.seqSyncUnsupported)
        let again = await second.syncBySeq(token: "t")
        XCTAssertEqual(again, .unavailable)
        XCTAssertEqual(server.syncCalls, [60])
        XCTAssertEqual(second.messages.last?.id, "m0070", "旧逻辑：最新页照常加载")
    }

    func testMessagesWithoutRoomSeqKeepLegacyBehaviourAndSortByTimestamp() async throws {
        let server = SeqFakeServer(visible: nil)
        server.legacyMessages = (1 ... 5).map {
            ChatMessage(id: "L\($0)", roomID: "r1", senderID: "p", senderName: "p", content: "l", status: .sent,
                        timestamp: base.addingTimeInterval(Double($0)))
        }
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertNil(controller.seqBook.state(roomID: room), "没有序号：不建立同步状态")
        XCTAssertEqual(controller.seqBook.observeLive(roomID: room, seq: nil), .unsequenced)
        XCTAssertEqual(server.syncCalls, [])
        XCTAssertEqual(controller.messages.map(\.id), ["L1", "L2", "L3", "L4", "L5"])
        XCTAssertTrue(try store.loadMessages(roomID: room).allSatisfy { $0.roomSeq == nil })
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(result, .unavailable)
    }

    func testMixedOldAndSequencedMessagesOrderBySeqThenTimestamp() throws {
        let (store, _) = try makeStore()
        // 升级前缓存：m1~m3 没有序号（旧消息）；升级后新到的 m4~m8 带序号。
        try store.saveMessages(roomID: room, messages: (1 ... 3).map { n in
            RedCodeMessageDraft(id: String(format: "m%04d", n), roomID: room, senderID: "peer", content: "old \(n)", timestamp: base.addingTimeInterval(Double(n)))
        })
        try store.upsertMessages(roomID: room, messages: (4 ... 8).map { seqMessage($0).cacheDraft })
        let loaded = try store.loadMessages(roomID: room).map(ChatMessage.init(cacheDraft:))
        XCTAssertEqual(loaded.map(\.id), (1 ... 8).map { String(format: "m%04d", $0) })
        XCTAssertEqual(loaded.prefix(3).compactMap(\.roomSeq), [], "旧消息保持无序号")
        XCTAssertEqual(loaded.suffix(5).compactMap(\.roomSeq), [4, 5, 6, 7, 8])
        // 并发提交窗口内时间与序号相反的两条：按序号；无序号的待发消息仍按时间。
        let late = ChatMessage(id: "x2", roomID: room, senderID: "p", senderName: "p", content: "b", status: .sent,
                               timestamp: base.addingTimeInterval(8.001), roomSeq: 10)
        let early = ChatMessage(id: "x1", roomID: room, senderID: "p", senderName: "p", content: "a", status: .sent,
                                timestamp: base.addingTimeInterval(8.002), roomSeq: 9)
        let pending = ChatMessage(id: "local-1", roomID: room, senderID: "me", senderName: "me", content: "p", status: .sending,
                                  timestamp: base.addingTimeInterval(20))
        let merged = ChatDetailController.mergeMessages(current: loaded + [pending], incoming: [late, early])
        XCTAssertEqual(merged.suffix(4).map(\.id), ["m0008", "x1", "x2", "local-1"])
    }

    func testEnteringRoomKeepsOldCacheOrderWhenServerHasNoSeq() async throws {
        let server = SeqFakeServer(visible: nil)
        server.legacyMessages = (1 ... 3).map {
            ChatMessage(id: "L\($0)", roomID: "r1", senderID: "p", senderName: "p", content: "l", status: .sent,
                        timestamp: base.addingTimeInterval(Double($0)))
        }
        let (store, _) = try makeStore()
        try store.saveMessages(roomID: room, messages: [
            RedCodeMessageDraft(id: "L1", roomID: room, senderID: "p", content: "l", timestamp: base.addingTimeInterval(1)),
        ])
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(controller.messages.map(\.id), ["L1", "L2", "L3"])
    }


    // MARK: 复核修复

    /// 迟到的旧房间补拉不得清掉新房间补拉的单飞标志（generation 守卫）。
    func testStaleSyncFromPreviousRoomDoesNotClearNewRoomsSingleFlight() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: "r1", token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.syncDelayNanoseconds = 200_000_000
        async let a = controller.syncBySeq(token: "t", reason: "A")
        try await Task.sleep(nanoseconds: 30_000_000)
        try await controller.enterRoom(roomID: "r2", token: "t", currentUserID: "me")
        server.appendVisible(61 ... 70)
        server.syncDelayNanoseconds = 600_000_000
        async let b = controller.syncBySeq(token: "t", reason: "B")
        try await Task.sleep(nanoseconds: 20_000_000)
        // A 在 ~200ms 返回，B 在 ~650ms 返回；A 返回之后、B 返回之前再来一次补拉必须并入 B 的单飞。
        try await Task.sleep(nanoseconds: 190_000_000)
        let c = await controller.syncBySeq(token: "t", reason: "C")
        XCTAssertEqual(c, .coalesced, "A 的迟到返回不能把 B 的单飞标志清掉")
        _ = await (a, b)
        XCTAssertEqual(server.maxConcurrentSyncs, 2, "A、B 两个房间各一条请求同时在途是切换瞬间的预期；之后不再有第三条并发")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: "r1"), 50, "被取消的旧补拉不推进旧房间状态")
    }

    func testOldServerFlagResetsOnAccountSwitchAndReauth() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.syncUnsupported = true
        _ = await controller.syncBySeq(token: "t")
        XCTAssertTrue(controller.seqSyncUnsupported)
        server.syncUnsupported = false
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "someone-else")
        XCTAssertFalse(controller.seqSyncUnsupported, "换账号后重新探测")
        server.syncUnsupported = true
        _ = await controller.syncBySeq(token: "t")
        XCTAssertTrue(controller.seqSyncUnsupported)
        controller.resetSeqSyncSupport()
        XCTAssertFalse(controller.seqSyncUnsupported, "重新 authed 时复位")
    }

    // MARK: 缓存清空 → 序号状态作废

    func testClearingCacheResetsInProcessSeqStateForRoomAndForAll() throws {
        let (store, _) = try makeStore()
        let book = RoomSeqBook.shared(for: store)
        book.seed(roomID: "a", syncedSeq: 10)
        book.recordBacklog(roomID: "a", newSyncedSeq: 900, gapFrom: 10, gapTo: 851, latestSeq: 900)
        book.seed(roomID: "b", syncedSeq: 5)
        try store.clear(roomID: "a")
        XCTAssertNil(book.state(roomID: "a"), "清空聊天记录：旧的 synced_seq 与缺口边界作废")
        XCTAssertEqual(book.syncedSeq(roomID: "b"), 5)
        try store.clearAll()
        XCTAssertNil(book.state(roomID: "b"), "退出登录 clearAll：换账号不沿用旧状态")
        XCTAssertEqual(book.observeLive(roomID: "b", seq: 99), .unsequenced)
    }

    func testHistoryClearedOnDetailControllerResetsSeqState() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50)
        try controller.applyHistoryCleared()
        XCTAssertNil(controller.seqBook.state(roomID: room))
        XCTAssertNil(try store.loadRoomSyncState(roomID: room))
    }

    // MARK: 本地待发行

    func testSyncDeletesReplacedLocalPendingRowFromCache() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        // 本地待发消息（内容与将到达的服务端消息相同，会被 mergeMessages 当作同一条替换）。
        let pending = ChatMessage(id: "local-1", roomID: room, senderID: "peer", senderName: "peer", content: "msg 51",
                                  status: .sending, timestamp: base.addingTimeInterval(51))
        try controller.applyIncomingMessage(pending)
        XCTAssertTrue(try store.loadMessages(roomID: room).contains { $0.id == "local-1" })
        server.appendVisible(51 ... 51)
        _ = await controller.syncBySeq(token: "t")
        XCTAssertFalse(controller.messages.contains { $0.id == "local-1" })
        let ids = try store.loadMessages(roomID: room).map(\.id)
        XCTAssertFalse(ids.contains("local-1"), "被替换的本地待发行同步从库里删除，重启后不会重复显示")
        XCTAssertTrue(ids.contains("m0051"))
        // store 级：deleteMessages 只删指定房间的指定 id。
        try store.upsertMessages(roomID: "other", messages: [RedCodeMessageDraft(id: "local-1", roomID: "other", senderID: "u", content: "x", timestamp: base)])
        try store.deleteMessages(roomID: room, ids: ["m0051"])
        XCTAssertEqual(try store.loadMessages(roomID: "other").map(\.id), ["local-1"])
        XCTAssertFalse(try store.loadMessages(roomID: room).contains { $0.id == "m0051" })
    }

    // MARK: 解码丢弃与解密失败

    func testDroppedMessageHoldsBackThroughSeqAndRetries() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.dropSeq = 55
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(result, .failed)
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 54, "只推进到被丢那条之前")
        server.dropSeq = nil
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all.first, 1, "按退避重试，不紧循环")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 60, "重试成功后补齐")
        XCTAssertTrue(controller.messages.contains { $0.id == "m0055" })
    }

    func testPageDecodingReportsDroppedMessageAndItsSeq() throws {
        let json = """
        {"messages":[{"id":"m1","room_id":"r1","sender_id":"u","room_seq":7},{"room_seq":9,"id":5},{"nothing":1}],
         "through_seq":10,"latest_seq":10,"has_more":false}
        """
        let page = try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(json.utf8))
        XCTAssertEqual(page.messages.map(\.id), ["m1"])
        XCTAssertEqual(page.droppedCount, 2)
        XCTAssertNil(page.droppedMinSeq, "有一条读不出序号，就无法证明最小序号，整体为 nil")
        let readable = """
        {"messages":[{"id":"m1","room_id":"r1","sender_id":"u","room_seq":7},{"room_seq":9,"id":5},{"room_seq":8,"id":6}],
         "through_seq":10,"latest_seq":10,"has_more":false}
        """
        let page2 = try JSONDecoder().decode(ChatMessageSyncPage.self, from: Data(readable.utf8))
        XCTAssertEqual(page2.droppedMinSeq, 8)
    }

    func testUndecryptableMessageDegradesInsteadOfFailingWholePage() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"])
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqSleep = { _ in }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(result, .synced(applied: 6), "单条解密失败不拖垮整页")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 56)
        XCTAssertTrue(controller.messages.contains { $0.id == "m0053" }, "降级为原样未解析消息保留")
        XCTAssertTrue(controller.messages.contains { $0.id == "m0056" })
    }

    // MARK: 复核修复：解码失败的出口、降级只限永久失败、清缓存取消在途补拉

    func testPersistentlyUndecodableMessageGivesUpAfterRetriesAndRecordsGap() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.dropSeq = 55
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10], "同一位置失败 4 次自动重试后不再重试")
        let state = try XCTUnwrap(controller.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 60, "越过坏消息，房间不再卡死")
        XCTAssertEqual(state.gapFromSeq, 54)
        XCTAssertEqual(state.gapToSeq, 61, "坏消息所在区间记成缺口边界，上滑 before_id 还能再试")
        XCTAssertTrue(controller.messages.contains { $0.id == "m0056" })
        XCTAssertFalse(controller.messages.contains { $0.id == "m0055" })
        let callsBefore = server.syncCalls.count
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        XCTAssertEqual(server.syncCalls.dropFirst(callsBefore).filter { $0 <= 54 }.count, 0, "之后的补拉从 60 起，不再碰坏消息")
        XCTAssertFalse(controller.seqBook.hasPendingGap(roomID: room))
    }

    func testUndecodableMessageWithoutReadableSeqNeverAdvancesPastIt() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let sleeps = Sleeps()
        let controller = makeController(server, store: store, sleeps: sleeps)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.dropSeq = 55
        server.dropUnknownSeq = true
        let first = await controller.syncBySeq(token: "t")
        XCTAssertEqual(first, .failed)
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50, "读不出序号：一步也不能越过")
        await controller.waitForSequenceWork()
        let state = try XCTUnwrap(controller.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 60)
        XCTAssertEqual(state.gapFromSeq, 50)
        XCTAssertEqual(state.gapToSeq, 61)
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10])
    }

    func testTransientResolveFailureFailsWholePageAndKeepsCachedPlaintext() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"], permanent: false)
        let sleeps = Sleeps()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqSleep = { seconds in sleeps.record(seconds) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        // 已解密并缓存的明文。
        try controller.applyIncomingMessage(ChatMessage(
            id: "m0053", roomID: room, senderID: "peer", senderName: "peer", content: "decrypted plaintext",
            status: .sent, timestamp: base.addingTimeInterval(53), roomSeq: 53
        ))
        server.appendVisible(51 ... 56)
        let first = await controller.syncBySeq(token: "t")
        XCTAssertEqual(first, .failed, "会话状态类错误不降级，整页失败走退避")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50, "瞬时错误不能当成已同步")
        XCTAssertEqual(controller.message(withID: "m0053")?.content, "decrypted plaintext", "缓存的明文不被覆盖")
        XCTAssertFalse(controller.messages.contains { $0.id == "m0056" })
        resolver.failingIDs = []
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all.first, 1)
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 56, "会话恢复后重试补齐")
    }

    func testPermanentFailureKeepsCachedPlaintextAndOtherwiseKeepsUndecryptedPlaceholder() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053", "m0054"], permanent: true)
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqSleep = { _ in }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        try controller.applyIncomingMessage(ChatMessage(
            id: "m0053", roomID: room, senderID: "peer", senderName: "peer", content: "decrypted plaintext",
            status: .sent, timestamp: base.addingTimeInterval(53), roomSeq: 53
        ))
        server.appendVisible(51 ... 56)
        let result = await controller.syncBySeq(token: "t")
        XCTAssertEqual(result, .synced(applied: 6), "永久失败按条降级，不卡死")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 56)
        XCTAssertEqual(controller.message(withID: "m0053")?.content, "decrypted plaintext", "已有明文不被原始消息覆盖")
        XCTAssertEqual(controller.message(withID: "m0053")?.roomSeq, 53)
        XCTAssertNotNil(controller.message(withID: "m0054"), "没有缓存时保留原始消息作未解密占位")
    }

    func testUndecryptedPlaceholderKeepsCiphertextAndMetadata() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = ChatDetailController(
            api: server, messageCacheStore: store, incomingResolver: ThrowingResolver(failingIDs: ["x"], permanent: true)
        )
        let metadata = ChatEncryptionMetadata(protocolName: "mls", version: 1, epoch: 3, senderDeviceID: "d1", contentType: "application")
        let raw = ChatMessage(
            id: "x", roomID: room, senderID: "peer", senderName: "peer", content: "", encryptedContent: "Y2lwaA==",
            encryptionMetadata: metadata, timestamp: base, roomSeq: 9
        )
        let degraded = try await controller.resolveDegrading(raw, account: "me", token: "t", cachedMessage: nil)
        XCTAssertEqual(degraded.encryptedContent, "Y2lwaA==")
        XCTAssertEqual(degraded.encryptionMetadata?.epoch, 3)
        XCTAssertTrue(degraded.isUndecryptedE2ee, "标记为未解密，进房或重连时还能重试")
        let merged = raw.merged(with: raw)
        XCTAssertEqual(merged.encryptedContent, "Y2lwaA==", "与缓存合并后不丢密文")
    }

    func testClearingCacheDuringInFlightSyncDoesNotWriteBack() async throws {
        for clearAll in [false, true] {
            let server = SeqFakeServer(visible: 1 ... 50)
            let (store, _) = try makeStore()
            let controller = makeController(server, store: store)
            try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
            server.appendVisible(51 ... 60)
            server.syncDelayNanoseconds = 150_000_000
            async let result = controller.syncBySeq(token: "t")
            try await Task.sleep(nanoseconds: 30_000_000)
            if clearAll { try store.clearAll() } else { try store.clear(roomID: room) }
            let outcome = await result
            XCTAssertEqual(outcome, .failed, "清缓存后在途补拉作废")
            XCTAssertTrue(try store.loadMessages(roomID: room).isEmpty, "旧补拉不能把消息写回刚清空的库 clearAll=\(clearAll)")
            XCTAssertNil(controller.seqBook.state(roomID: room))
            await controller.waitForSequenceWork()
        }
    }

    /// 可注入时钟：每次退避睡眠推进 `step` 秒，模拟真实时间流逝。
    private final class FakeClock: @unchecked Sendable {
        private let lock = NSLock()
        private var now = Date(timeIntervalSince1970: 1_800_000_000)
        func read() -> Date { lock.withLock { now } }
        func advance(_ seconds: TimeInterval) { lock.withLock { now = now.addingTimeInterval(seconds) } }
    }

    private func makeClockedController(
        _ server: SeqFakeServer, store: GRDBMessageCacheStore, resolver: ThrowingResolver, sleeps: Sleeps, clock: FakeClock, step: TimeInterval
    ) -> ChatDetailController {
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqNow = { clock.read() }
        controller.seqSleep = { seconds in sleeps.record(seconds); clock.advance(step) }
        return controller
    }

    func testPersistentTransientResolveFailureGivesUpAfterRetriesAndRecordsGap() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053", "m0055"], permanent: false)
        let sleeps = Sleeps()
        let clock = FakeClock()
        let controller = makeClockedController(server, store: store, resolver: resolver, sleeps: sleeps, clock: clock, step: 30)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        try controller.applyIncomingMessage(ChatMessage(
            id: "m0055", roomID: room, senderID: "peer", senderName: "peer", content: "decrypted plaintext",
            status: .sent, timestamp: base.addingTimeInterval(55), roomSeq: 55
        ))
        server.appendVisible(51 ... 60)
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10], "同一位置连续瞬时失败按退避重试 4 次，每页只计一次")
        // 退避用尽时累计只过了 120 秒（>= 60），下一次触发才降级。
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        let state = try XCTUnwrap(controller.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 60, "会话持续不可用也不会永久卡住")
        XCTAssertEqual(state.gapFromSeq, 52)
        XCTAssertEqual(state.gapToSeq, 56, "降级区间记成缺口，不静默越过")
        XCTAssertNotNil(controller.message(withID: "m0053"), "降级为未解密占位")
        XCTAssertEqual(controller.message(withID: "m0055")?.content, "decrypted plaintext", "有缓存明文就沿用")
        XCTAssertTrue(controller.messages.contains { $0.id == "m0060" })
    }

    func testLastMessagePersistentlyFailingIsDegradedWithoutAnyExternalTrigger() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0056"], permanent: false)
        let sleeps = Sleeps()
        let clock = FakeClock()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqNow = { clock.read() }
        controller.seqSleep = { seconds in sleeps.record(seconds); clock.advance(seconds) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(Array(sleeps.all.prefix(4)), [1, 2, 5, 10], "先按退避重试")
        XCTAssertTrue(sleeps.all.dropFirst(4).allSatisfy { $0 == 10 }, "退避用尽后按固定 10 秒继续")
        XCTAssertGreaterThan(sleeps.all.count, 4)
        XCTAssertLessThan(sleeps.all.count, 20, "满足降级条件后停止，不无限重试")
        let state = try XCTUnwrap(controller.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 56, "没有任何外部触发也会降级并推进")
        XCTAssertEqual(state.gapFromSeq, 55)
        XCTAssertNotNil(controller.message(withID: "m0056"))
    }

    func testNetworkErrorsStillStopAfterBackoffLimit() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0056"], permanent: false)
        resolver.transport = true
        let sleeps = Sleeps()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqSleep = { seconds in sleeps.record(seconds) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10], "网络类错误仍按上限放弃")
    }

    func testNetworkErrorsNeverCountTowardDegrade() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"], permanent: false)
        resolver.transport = true
        let clock = FakeClock()
        let controller = makeClockedController(server, store: store, resolver: resolver, sleeps: Sleeps(), clock: clock, step: 120)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        for _ in 0 ..< 10 {
            clock.advance(120)
            let result = await controller.syncBySeq(token: "t")
            XCTAssertEqual(result, .failed)
        }
        await controller.waitForSequenceWork()
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50, "网络类错误只退避，不降级、不越过")
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq)
        XCTAssertNil(controller.message(withID: "m0053"))
        resolver.failingIDs = []
        _ = await controller.syncBySeq(token: "t")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 56, "网络恢复后正常补齐")
    }

    func testShortSessionFlapDoesNotDegrade() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"], permanent: false)
        let clock = FakeClock()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqNow = { clock.read() }
        // 自动重试的等待一直挂起：这里只验证“外部触发多次但持续不足 60 秒”不降级。
        controller.seqSleep = { _ in try? await Task.sleep(nanoseconds: 600_000_000_000) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        // 触发次数已远超自动重试上限，但持续不足 60 秒：不降级。
        for _ in 0 ..< 8 { _ = await controller.syncBySeq(token: "t", reason: "reenter") }
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 50)
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq)
        clock.advance(61)
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        XCTAssertEqual(controller.seqBook.syncedSeq(roomID: room), 56, "持续超过 60 秒才降级")
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.gapFromSeq, 52)
    }

    func testDegradeAndDropOnSamePageRecordsCompleteGapWithSingleCount() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053", "m0054"], permanent: false)
        let sleeps = Sleeps()
        let clock = FakeClock()
        let controller = makeClockedController(server, store: store, resolver: resolver, sleeps: sleeps, clock: clock, step: 30)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.dropSeq = 57
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        XCTAssertEqual(sleeps.all, [1, 2, 5, 10], "两类失败共用一次计数，不会重复累加")
        let state = try XCTUnwrap(controller.seqBook.state(roomID: room))
        XCTAssertEqual(state.syncedSeq, 60)
        XCTAssertEqual(state.gapFromSeq, 52, "起点取降级与丢弃两者较小值")
        XCTAssertEqual(state.gapToSeq, 61)
        XCTAssertNotNil(controller.message(withID: "m0053"))
        XCTAssertNotNil(controller.message(withID: "m0054"))
        XCTAssertNil(controller.message(withID: "m0057"))
    }

    func testGapBackfillReplacesDegradedPlaceholderThenClearsGap() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"], permanent: false)
        let clock = FakeClock()
        let controller = makeClockedController(server, store: store, resolver: resolver, sleeps: Sleeps(), clock: clock, step: 30)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56, encrypted: true)
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.gapFromSeq, 52)
        XCTAssertEqual(controller.message(withID: "m0053")?.isUndecryptedE2ee, true)
        server.beforeReturnsEmpty = true
        // 会话仍不可用：回填重试失败，缺口保留。
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertNotNil(controller.seqBook.state(roomID: room)?.gapFromSeq, "占位仍未解析，缺口不能被清掉")
        // 会话恢复：回填重新解析占位，替换并写库，缺口清除。
        resolver.failingIDs = []
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.message(withID: "m0053")?.content, "decrypted m0053")
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq)
        XCTAssertEqual(try store.loadMessages(roomID: room).first { $0.id == "m0053" }?.content, "decrypted m0053", "写回缓存库")
    }

    func testLoadOlderCountsMessagesFilledFromGapWhenBeforePageIsEmpty() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true
        let added = await second.loadOlderMessages(token: "t")
        XCTAssertEqual(added, second.olderMessages.count, "返回值包含缺口按序号补回的条数")
        XCTAssertGreaterThan(added ?? 0, 0)
    }

    func testGapBackfillDoesNotWriteBackAfterCacheCleared() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true
        server.syncDelayNanoseconds = 150_000_000
        async let added = second.loadOlderMessages(token: "t")
        try await Task.sleep(nanoseconds: 40_000_000)
        try store.clearAll()
        _ = await added
        XCTAssertTrue(second.olderMessages.isEmpty, "清缓存后旧回填不得写回")
        XCTAssertNil(second.seqBook.state(roomID: room))
    }

    func testClearingCacheWhileResolvingDoesNotWriteBackOrPolluteBackoff() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053"], permanent: false)
        let sleeps = Sleeps()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqSleep = { seconds in sleeps.record(seconds) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56)
        resolver.delayNanoseconds = 150_000_000
        async let result = controller.syncBySeq(token: "t")
        try await Task.sleep(nanoseconds: 40_000_000)
        try store.clearAll()
        let outcome = await result
        XCTAssertEqual(outcome, .failed)
        XCTAssertTrue(try store.loadMessages(roomID: room).isEmpty)
        XCTAssertEqual(controller.seqBook.failureCount(roomID: room), 0, "旧补拉不能污染失败计数")
        await controller.waitForSequenceWork()
        XCTAssertTrue(sleeps.all.isEmpty, "旧补拉不能排退避重试")
    }

    func testGapFillKeepsGapWhenSameMessageStillUndecodable() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700)
        let second = makeController(server, store: store)
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true
        server.dropSeq = 35
        _ = await second.loadOlderMessages(token: "t")
        let state = try XCTUnwrap(second.seqBook.state(roomID: room))
        XCTAssertEqual(state.gapFromSeq, 34, "只收缩到坏消息之前，坏消息所在缺口保留")
        XCTAssertNotEqual(second.olderHistoryState, .exhausted)
        XCTAssertTrue(second.olderMessages.contains { $0.roomSeq == 34 })
        XCTAssertFalse(second.olderMessages.contains { $0.roomSeq == 35 })
    }

    /// 降级后的占位：加密消息 51...56（`failing` 在会话不可用时降级），缺口记为 (first-1, last+1)。
    private func makeDegradedRoom(
        failing: Set<String>, store: any MessageCacheStore, server: SeqFakeServer? = nil
    ) async throws -> (ChatDetailController, SeqFakeServer, ThrowingResolver, FakeClock) {
        let server = server ?? SeqFakeServer(visible: 1 ... 50)
        let resolver = ThrowingResolver(failingIDs: failing, permanent: false)
        let clock = FakeClock()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqNow = { clock.read() }
        controller.seqSleep = { _ in clock.advance(30) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 56, encrypted: true)
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        _ = await controller.syncBySeq(token: "t", reason: "reenter")
        server.beforeReturnsEmpty = true
        return (controller, server, resolver, clock)
    }

    func testBackfillReplacesPlaceholderInOlderMessagesAndPersists() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700, encrypted: true)
        let resolver = ThrowingResolver(failingIDs: [], permanent: true)
        let clock = FakeClock()
        let second = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        second.seqNow = { clock.read() }
        second.seqSleep = { _ in }
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true
        resolver.failingIDs = ["m0035"]
        _ = await second.loadOlderMessages(token: "t")
        XCTAssertEqual(second.olderMessages.first { $0.id == "m0035" }?.isUndecryptedE2ee, true, "永久失败的占位进入 olderMessages")
        XCTAssertEqual(second.seqBook.state(roomID: room)?.gapFromSeq, 34, "占位前的缺口收缩，占位本身仍算缺口")
        resolver.failingIDs = []
        clock.advance(31)
        _ = await second.loadOlderMessages(token: "t")
        XCTAssertEqual(second.olderMessages.first { $0.id == "m0035" }?.content, "decrypted m0035")
        XCTAssertEqual(try store.loadMessages(roomID: room).first { $0.id == "m0035" }?.content, "decrypted m0035", "olderMessages 里的替换也写库")
    }

    func testBackfillPersistFailureKeepsPlaceholderUnresolvedAndGapOpen() async throws {
        let (inner, _) = try makeStore()
        let store = UpsertFailingStore(inner)
        let (controller, _, resolver, _) = try await makeDegradedRoom(failing: ["m0053"], store: store)
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.gapFromSeq, 52)
        resolver.failingIDs = []
        store.failUpserts = true
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.message(withID: "m0053")?.isUndecryptedE2ee, true, "写库失败：占位保持未解决")
        XCTAssertNotNil(controller.seqBook.state(roomID: room)?.gapFromSeq, "写库失败不能清缺口")
        store.failUpserts = false
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.message(withID: "m0053")?.content, "decrypted m0053")
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq)
    }

    func testUnrecoverablePlaceholderMarkIsSetClearedAndReset() async throws {
        let (store, _) = try makeStore()
        let (controller, _, resolver, _) = try await makeDegradedRoom(failing: ["m0053"], store: store)
        XCTAssertTrue(controller.seqUnrecoverablePlaceholders.isEmpty)
        resolver.permanent = true
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.seqUnrecoverablePlaceholders, ["m0053"], "重试得到永久失败：标记")
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq, "已标记的占位不再卡住缺口")
        controller.leaveRoom()
        XCTAssertTrue(controller.seqUnrecoverablePlaceholders.isEmpty, "离开房间重置标记")
    }

    func testBackfillWithSeveralPlaceholdersPartialSuccess() async throws {
        let (store, _) = try makeStore()
        let (controller, _, resolver, _) = try await makeDegradedRoom(failing: ["m0053", "m0055"], store: store)
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.gapFromSeq, 52)
        resolver.failingIDs = ["m0055"]
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.message(withID: "m0053")?.content, "decrypted m0053", "成功的那条已替换")
        XCTAssertEqual(controller.message(withID: "m0055")?.isUndecryptedE2ee, true)
        XCTAssertNotNil(controller.seqBook.state(roomID: room)?.gapFromSeq, "仍有占位未解决，缺口保留")
        resolver.failingIDs = []
        _ = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(controller.message(withID: "m0055")?.content, "decrypted m0055")
        XCTAssertNil(controller.seqBook.state(roomID: room)?.gapFromSeq)
    }

    func testGapFetchCooldownAvoidsRepeatedSyncForUnchangedGap() async throws {
        let server = SeqFakeServer(visible: 1 ... 30)
        let (store, _) = try makeStore()
        let first = makeController(server, store: store)
        try await first.enterRoom(roomID: room, token: "t", currentUserID: "me")
        first.leaveRoom()
        server.appendVisible(31 ... 700)
        let clock = FakeClock()
        let second = makeController(server, store: store)
        second.seqNow = { clock.read() }
        try await second.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.beforeReturnsEmpty = true
        server.dropSeq = 35
        _ = await second.loadOlderMessages(token: "t")
        let afterFirst = server.syncCalls.count
        _ = await second.loadOlderMessages(token: "t")
        _ = await second.loadOlderMessages(token: "t")
        XCTAssertEqual(server.syncCalls.count, afterFirst, "同一缺口边界冷却内不重复请求 sync")
        clock.advance(31)
        _ = await second.loadOlderMessages(token: "t")
        XCTAssertEqual(server.syncCalls.count, afterFirst + 1, "冷却过后允许再请求")
    }

    func testPageAttemptIsCountedOnceEvenWithSeveralDegradedMessagesAndDrops() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let resolver = ThrowingResolver(failingIDs: ["m0053", "m0054"], permanent: false)
        let clock = FakeClock()
        let controller = ChatDetailController(api: server, messageCacheStore: store, incomingResolver: resolver)
        controller.seqNow = { clock.read() }
        controller.seqSleep = { _ in clock.advance(30) }
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.dropSeq = 57
        _ = await controller.syncBySeq(token: "t")
        await controller.waitForSequenceWork()
        // 第 5 次触发放弃降级：两条降级加一条丢弃，也只计一次。
        XCTAssertEqual(controller.seqLastPageAttempts, 5, "同页只计一次")
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.syncedSeq, 60)
        XCTAssertEqual(controller.seqBook.state(roomID: room)?.gapFromSeq, 52)
    }

    // MARK: 上拉历史（控制器层）

    func testLoadOlderDoesNotRetriggerWhileLoadingAndStopsWhenExhaustedAndRetriesAfterFailure() async throws {
        let server = SeqFakeServer(visible: 1 ... 120)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        XCTAssertEqual(controller.olderHistoryState, .more)
        // 加载中不重复触发。
        server.loadDelayNanoseconds = 80_000_000
        let loadsBefore = server.loads.count
        async let a = controller.loadOlderMessages(token: "t")
        async let b = controller.loadOlderMessages(token: "t")
        let results = await [a, b]
        XCTAssertEqual(results.compactMap { $0 }.count, 1, "并发触发只有一次生效")
        XCTAssertEqual(server.loads.count - loadsBefore, 1)
        XCTAssertEqual(controller.olderMessages.count, 50)
        server.loadDelayNanoseconds = 0
        // 失败后可再次触发。
        server.failBeforeLoads = 1
        let failed = await controller.loadOlderMessages(token: "t")
        XCTAssertNil(failed)
        XCTAssertEqual(controller.olderHistoryState, .failed)
        let retried = await controller.loadOlderMessages(token: "t")
        XCTAssertEqual(retried, 20, "失败后再次触发成功补回剩余 20 条")
        // 到头后停止触发。
        var guardCount = 0
        while controller.olderHistoryState == .more, guardCount < 5 { _ = await controller.loadOlderMessages(token: "t"); guardCount += 1 }
        XCTAssertEqual(controller.olderHistoryState, .exhausted)
        let loads = server.loads.count
        let none = await controller.loadOlderMessages(token: "t")
        XCTAssertNil(none)
        XCTAssertEqual(server.loads.count, loads, "到头后不再请求")
        XCTAssertEqual(controller.displayedMessages.compactMap(\.roomSeq), Array(1 ... 120).map(Int64.init), "合并 olderMessages 与 messages，序号连续")
    }

    func testClearingAnotherRoomDoesNotCancelCurrentSync() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, _) = try makeStore()
        let controller = makeController(server, store: store)
        try await controller.enterRoom(roomID: room, token: "t", currentUserID: "me")
        server.appendVisible(51 ... 60)
        server.syncDelayNanoseconds = 100_000_000
        async let result = controller.syncBySeq(token: "t")
        try await Task.sleep(nanoseconds: 20_000_000)
        try store.clear(roomID: "other-room")
        let outcome = await result
        XCTAssertEqual(outcome, .synced(applied: 10))
    }

    func testUpsertAndDeleteMessagesRunInOneCall() throws {
        let (store, _) = try makeStore()
        func draft(_ id: String, room: String = "r1") -> RedCodeMessageDraft {
            RedCodeMessageDraft(id: id, roomID: room, senderID: "u", content: id, timestamp: base)
        }
        try store.upsertMessages(roomID: "r1", messages: [draft("local-1"), draft("keep")])
        try store.upsertMessages(roomID: "r2", messages: [draft("local-1", room: "r2")])
        try store.upsertAndDeleteMessages(roomID: "r1", upserts: [draft("srv-1")], deletingIDs: ["local-1"])
        XCTAssertEqual(Set(try store.loadMessages(roomID: "r1").map(\.id)), ["keep", "srv-1"])
        XCTAssertEqual(try store.loadMessages(roomID: "r2").map(\.id), ["local-1"], "只删指定房间")
        try store.upsertAndDeleteMessages(roomID: "r1", upserts: [], deletingIDs: ["keep"])
        XCTAssertEqual(try store.loadMessages(roomID: "r1").map(\.id), ["srv-1"])
    }

    // MARK: 实时控制器：authed / 前台 / 推送唤醒 / 会话列表 latest_seq

    private func makeRealtime(_ server: SeqFakeServer, store: GRDBMessageCacheStore, database: RedCodeDatabase, socket: SeqFakeSocket) -> (ChatRealtimeController, ChatListController) {
        let list = ChatListController(api: server, cacheStore: GRDBChatSummaryCacheStore(database: database))
        let realtime = ChatRealtimeController(webSocket: socket, listController: list, messageCacheStore: store)
        return (realtime, list)
    }

    func testAuthedCatchesUpActiveRoomBySeqAndSkipsLegacySinceID() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, database) = try makeStore()
        let socket = SeqFakeSocket()
        let (realtime, _) = makeRealtime(server, store: store, database: database, socket: socket)
        let detail = makeController(server, store: store)
        detail.fillsHistoryGaps = true
        try await detail.enterRoom(roomID: room, token: "t", currentUserID: "me")
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(detail, roomID: room)
        server.appendVisible(51 ... 58)
        await socket.emit(WebSocketServerEvent(type: "authed"))
        try await waitUntil { detail.seqBook.syncedSeq(roomID: self.room) == 58 }
        XCTAssertEqual(server.syncCalls.first, 50)
        XCTAssertTrue(server.loads.allSatisfy { $0.since == nil }, "按序号追平后不再走 since_id")
        await realtime.stop()
    }

    func testRealtimeFrameWithSkippedSeqTriggersSyncAfterWindow() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, database) = try makeStore()
        let socket = SeqFakeSocket()
        let (realtime, _) = makeRealtime(server, store: store, database: database, socket: socket)
        let detail = makeController(server, store: store)
        try await detail.enterRoom(roomID: room, token: "t", currentUserID: "me")
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(detail, roomID: room)
        server.appendVisible(51 ... 53)
        await socket.emit(messageEvent(seqMessage(53)))
        try await waitUntil { detail.seqBook.syncedSeq(roomID: self.room) == 53 }
        XCTAssertEqual(server.syncCalls, [50])
        XCTAssertEqual(detail.messages.suffix(4).map(\.id), ["m0050", "m0051", "m0052", "m0053"])
        await realtime.stop()
    }

    func testConsecutiveFramesAdvanceWithoutSync() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, database) = try makeStore()
        let socket = SeqFakeSocket()
        let (realtime, _) = makeRealtime(server, store: store, database: database, socket: socket)
        let detail = makeController(server, store: store)
        try await detail.enterRoom(roomID: room, token: "t", currentUserID: "me")
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(detail, roomID: room)
        await socket.emit(messageEvent(seqMessage(51)))
        await socket.emit(messageEvent(seqMessage(52)))
        try await waitUntil { detail.seqBook.syncedSeq(roomID: self.room) == 52 }
        try await Task.sleep(nanoseconds: 50_000_000)
        XCTAssertEqual(server.syncCalls, [])
        XCTAssertEqual(detail.messages.last?.roomSeq, 52)
        await realtime.stop()
    }

    func testChatListLatestSeqMarksOtherRoomBehindAndOpeningCatchesUp() async throws {
        let server = SeqFakeServer(visible: 1 ... 40)
        let (store, database) = try makeStore()
        let socket = SeqFakeSocket()
        let (realtime, list) = makeRealtime(server, store: store, database: database, socket: socket)
        // 房间 r2 之前打开过（有状态），之后别处有新消息。
        let other = SeqFakeServer(visible: 1 ... 40, room: "r2")
        let previous = makeController(other, store: store)
        try await previous.enterRoom(roomID: "r2", token: "t", currentUserID: "me")
        previous.leaveRoom()
        other.appendVisible(41 ... 47)
        var summary = ChatSummary(roomID: "r2", displayName: "Two", roomType: .group)
        summary.latestSeq = 47
        server.chats = [summary]
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.syncRooms(["r2"])
        // 会话列表重读（如 room_created 事件、重连、回前台）带回 latest_seq。
        await socket.emit(WebSocketServerEvent(type: "room_created"))
        try await waitUntil { realtime.seqBook.isBehind(roomID: "r2") }
        XCTAssertEqual(list.chats.first?.latestSeq, 47)
        XCTAssertEqual(other.syncCalls, [], "未打开的房间不追平")
        let opened = makeController(other, store: store)
        try await opened.enterRoom(roomID: "r2", token: "t", currentUserID: "me")
        XCTAssertEqual(other.syncCalls, [40], "打开时按序号追平")
        XCTAssertFalse(realtime.seqBook.isBehind(roomID: "r2"))
        XCTAssertEqual(opened.messages.last?.roomSeq, 47)
        await realtime.stop()
    }

    func testForegroundAndPushWakeCatchUpActiveRoom() async throws {
        let server = SeqFakeServer(visible: 1 ... 50)
        let (store, database) = try makeStore()
        let socket = SeqFakeSocket()
        let (realtime, _) = makeRealtime(server, store: store, database: database, socket: socket)
        let detail = makeController(server, store: store)
        try await detail.enterRoom(roomID: room, token: "t", currentUserID: "me")
        await realtime.start(token: "t", currentUserID: "me")
        await realtime.attachDetailController(detail, roomID: room)

        server.appendVisible(51 ... 55)
        await realtime.updatePresence(foreground: false)
        await realtime.updatePresence(foreground: true)
        try await waitUntil { detail.seqBook.syncedSeq(roomID: self.room) == 55 }
        XCTAssertEqual(server.syncCalls.first, 50, "回前台按序号追平")

        server.appendVisible(56 ... 60)
        await realtime.handlePushWake(roomID: room)
        XCTAssertEqual(detail.seqBook.syncedSeq(roomID: room), 60, "推送唤醒按序号追平当前房间")
        let before = server.syncCalls.count
        await realtime.handlePushWake(roomID: "some-other-room")
        try await Task.sleep(nanoseconds: 50_000_000)
        XCTAssertEqual(server.syncCalls.count, before, "推送所指房间不是当前房间：只重读会话列表，不追平当前房间")
        await realtime.stop()
    }

    // MARK: 工具

    private func messageEvent(_ message: ChatMessage) -> WebSocketServerEvent {
        var fields: [String: JSONValue] = [
            "id": .string(message.id), "room_id": .string(message.roomID), "sender_id": .string(message.senderID),
            "sender_username": .string(message.senderName), "content": .string(message.content),
            "message_type": .string("text"), "created_at": .string(ISO8601DateFormatter().string(from: message.timestamp)),
        ]
        if let seq = message.roomSeq { fields["room_seq"] = .number(Double(seq)) }
        return WebSocketServerEvent(type: "message", fields: fields)
    }

    private func waitUntil(timeout: TimeInterval = 5, _ condition: () async -> Bool) async throws {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if await condition() { return }
            try await Task.sleep(nanoseconds: 20_000_000)
        }
        XCTFail("条件未在 \(timeout)s 内满足")
    }
}

/// 服务端替身：带房间序号的消息（可见集合 + 本人不可见的合法空号）、`messages/sync`、最新页与 `before_id`。
private final class SeqFakeServer: ChatAPIService, @unchecked Sendable {
    private let lock = NSLock()
    private let room: String
    private let base = Date(timeIntervalSince1970: 1_800_000_000)
    private var visible: [Int64: ChatMessage] = [:]
    private var latest: Int64
    private var _syncCalls: [Int64] = []
    private var _loads: [(before: String?, since: String?)] = []
    private var _concurrent = 0
    private var _maxConcurrent = 0
    private var _syncFailures = 0
    private var _syncUnsupported = false
    private var _delay: UInt64 = 0
    private var _beforeEmpty = false
    private var _dropSeq: Int64?
    private var _dropUnknownSeq = false
    var dropUnknownSeq: Bool {
        get { lock.withLock { _dropUnknownSeq } }
        set { lock.withLock { _dropUnknownSeq = newValue } }
    }
    var dropSeq: Int64? {
        get { lock.withLock { _dropSeq } }
        set { lock.withLock { _dropSeq = newValue } }
    }
    private var _failBeforeLoads = 0
    var failBeforeLoads: Int {
        get { lock.withLock { _failBeforeLoads } }
        set { lock.withLock { _failBeforeLoads = newValue } }
    }
    private var _loadDelay: UInt64 = 0
    var loadDelayNanoseconds: UInt64 {
        get { lock.withLock { _loadDelay } }
        set { lock.withLock { _loadDelay = newValue } }
    }
    var legacyMessages: [ChatMessage] = []
    var chats: [ChatSummary] = []

    init(visible: ClosedRange<Int>?, hidden: ClosedRange<Int>? = nil, room: String = "r1") {
        self.room = room
        var top: Int64 = 0
        var map: [Int64: ChatMessage] = [:]
        for n in visible.map({ Array($0) }) ?? [] {
            map[Int64(n)] = Self.make(n, room: room, base: base)
            top = max(top, Int64(n))
        }
        for n in hidden.map({ Array($0) }) ?? [] { top = max(top, Int64(n)) }
        self.visible = map
        self.latest = top
    }

    private static func make(_ n: Int, room: String, base: Date, encrypted: Bool = false) -> ChatMessage {
        ChatMessage(id: String(format: "m%04d", n), roomID: room, senderID: "peer", senderName: "peer",
                    content: encrypted ? "" : "msg \(n)", encryptedContent: encrypted ? "Y2lwaGVydGV4dA==" : nil,
                    encryptionMetadata: encrypted ? ChatEncryptionMetadata(
                        protocolName: "mls", version: 1, epoch: 1, senderDeviceID: "d", contentType: "application"
                    ) : nil,
                    status: .sent, timestamp: base.addingTimeInterval(Double(n)), roomSeq: Int64(n))
    }

    func appendVisible(_ range: ClosedRange<Int>, encrypted: Bool = false) {
        lock.withLock {
            for n in range { visible[Int64(n)] = Self.make(n, room: room, base: base, encrypted: encrypted) }
            latest = max(latest, Int64(range.upperBound))
        }
    }

    func setLatest(_ seq: Int64) { lock.withLock { latest = seq } }

    var syncCalls: [Int64] { lock.withLock { _syncCalls } }
    var loads: [(before: String?, since: String?)] { lock.withLock { _loads } }
    var maxConcurrentSyncs: Int { lock.withLock { _maxConcurrent } }
    var syncFailures: Int {
        get { lock.withLock { _syncFailures } }
        set { lock.withLock { _syncFailures = newValue } }
    }
    var syncUnsupported: Bool {
        get { lock.withLock { _syncUnsupported } }
        set { lock.withLock { _syncUnsupported = newValue } }
    }
    var syncDelayNanoseconds: UInt64 {
        get { lock.withLock { _delay } }
        set { lock.withLock { _delay = newValue } }
    }
    var beforeReturnsEmpty: Bool {
        get { lock.withLock { _beforeEmpty } }
        set { lock.withLock { _beforeEmpty = newValue } }
    }

    func fetchChats(token: String) async throws -> [ChatSummary] { chats }

    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] {
        let (sorted, legacy, beforeEmpty): ([ChatMessage], [ChatMessage], Bool) = lock.withLock {
            _loads.append((beforeID, sinceID))
            return (visible.values.sorted { $0.roomSeq! < $1.roomSeq! }, legacyMessages, _beforeEmpty)
        }
        if !legacy.isEmpty { return Array(legacy.sorted { $0.timestamp < $1.timestamp }.suffix(limit)) }
        let loadDelay = lock.withLock { _loadDelay }
        if loadDelay > 0 { try await Task.sleep(nanoseconds: loadDelay) }
        if beforeID != nil {
            let fail: Bool = lock.withLock {
                if _failBeforeLoads > 0 { _failBeforeLoads -= 1; return true }
                return false
            }
            if fail { throw NetworkFailure(kind: .offline, message: "offline") }
        }
        if let beforeID {
            if beforeEmpty { return [] }
            guard let index = sorted.firstIndex(where: { $0.id == beforeID }) else { return Array(sorted.suffix(limit)) }
            return Array(sorted[max(0, index - limit) ..< index])
        }
        return Array(sorted.suffix(limit))
    }

    func syncMessages(roomID: String, afterSeq: Int64, limit: Int, token: String) async throws -> ChatMessageSyncPage {
        let (unsupported, delay): (Bool, UInt64) = lock.withLock {
            _syncCalls.append(afterSeq)
            _concurrent += 1
            _maxConcurrent = max(_maxConcurrent, _concurrent)
            return (_syncUnsupported, _delay)
        }
        defer { lock.withLock { _concurrent -= 1 } }
        if delay > 0 { try await Task.sleep(nanoseconds: delay) }
        if unsupported { throw NetworkFailure(kind: .notFound, message: "404", statusCode: 404) }
        let failing: Bool = lock.withLock {
            if _syncFailures > 0 { _syncFailures -= 1; return true }
            return false
        }
        if failing { throw NetworkFailure(kind: .offline, message: "offline") }
        return lock.withLock {
            let through = min(afterSeq + Int64(limit), latest)
            var messages = visible.values.filter { $0.roomSeq! > afterSeq && $0.roomSeq! <= through }.sorted { $0.roomSeq! < $1.roomSeq! }
            var dropped = 0
            if let drop = _dropSeq, messages.contains(where: { $0.roomSeq == drop }) {
                messages.removeAll { $0.roomSeq == drop }
                dropped = 1
            }
            return ChatMessageSyncPage(messages: messages, throughSeq: max(through, afterSeq), latestSeq: latest, hasMore: through < latest,
                                       droppedCount: dropped, droppedMinSeq: dropped > 0 && !_dropUnknownSeq ? _dropSeq : nil)
        }
    }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .invalidResponse, message: "unused")
    }
    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {}
    func deleteChat(roomID: String, token: String) async throws {}
    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage { throw NetworkFailure(kind: .notFound, message: "") }
    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}
    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }
    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

private actor SeqFakeSocket: ChatWebSocketService {
    private let stream: AsyncStream<WebSocketServerEvent>
    private let continuation: AsyncStream<WebSocketServerEvent>.Continuation
    private var status: WebSocketConnectionStatus = .disconnected

    init() {
        var continuation: AsyncStream<WebSocketServerEvent>.Continuation!
        stream = AsyncStream { continuation = $0 }
        self.continuation = continuation
    }

    func connect(accessToken: String?) async throws { status = .authenticated }
    func disconnect() async { status = .disconnected }
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { stream }
    func snapshot() async -> WebSocketClientSnapshot { WebSocketClientSnapshot(status: status) }
    func emit(_ event: WebSocketServerEvent) { continuation.yield(event) }
}

@MainActor
private final class ThrowingResolver: IncomingChatMessageResolving {
    var failingIDs: Set<String>
    var permanent: Bool
    var delayNanoseconds: UInt64 = 0
    /// 失败属于网络/传输类（不计入降级次数）。
    var transport = false
    init(failingIDs: Set<String>, permanent: Bool = true) {
        self.failingIDs = failingIDs
        self.permanent = permanent
    }
    func resolve(_ message: ChatMessage, source: E2eeMessageSource, accountID: String, token: String, cachedMessage: ChatMessage?) async throws -> ChatMessage {
        if delayNanoseconds > 0 { try? await Task.sleep(nanoseconds: delayNanoseconds) }
        if failingIDs.contains(message.id) {
            throw E2eeIncomingMessageResolverError(
                permanent ? "E2EE 消息解密失败" : "E2EE 会话未登录", isPermanent: permanent, isTransport: transport
            )
        }
        if message.isUndecryptedE2ee {
            return message.replacingDecryptedContent("decrypted \(message.id)", parts: [], messageType: message.messageType)
        }
        return message
    }
    func rememberResolved(_ message: ChatMessage, accountID: String) {}
}


/// 包装真实 GRDB 存储，可让 `upsertMessages` 失败（回填写库失败的测试用）。
@MainActor
private final class UpsertFailingStore: MessageCacheStore {
    let inner: GRDBMessageCacheStore
    var failUpserts = false
    init(_ inner: GRDBMessageCacheStore) { self.inner = inner }
    func listRoomIDs() throws -> [String] { try inner.listRoomIDs() }
    func loadMessages(roomID: String) throws -> [RedCodeMessageDraft] { try inner.loadMessages(roomID: roomID) }
    func saveMessages(roomID: String, messages: [RedCodeMessageDraft]) throws { try inner.saveMessages(roomID: roomID, messages: messages) }
    func upsertMessages(roomID: String, messages: [RedCodeMessageDraft]) throws {
        if failUpserts { throw NSError(domain: "test", code: 1) }
        try inner.upsertMessages(roomID: roomID, messages: messages)
    }
    func maxRoomSeq(roomID: String) throws -> Int64? { try inner.maxRoomSeq(roomID: roomID) }
    func loadRoomSyncState(roomID: String) throws -> RoomSyncState? { try inner.loadRoomSyncState(roomID: roomID) }
    func saveRoomSyncState(_ state: RoomSyncState) throws { try inner.saveRoomSyncState(state) }
    func deleteMessages(roomID: String, ids: [String]) throws { try inner.deleteMessages(roomID: roomID, ids: ids) }
    func upsertAndDeleteMessages(roomID: String, upserts: [RedCodeMessageDraft], deletingIDs: [String]) throws {
        try inner.upsertAndDeleteMessages(roomID: roomID, upserts: upserts, deletingIDs: deletingIDs)
    }
    func clear(roomID: String) throws { try inner.clear(roomID: roomID) }
    func clearAll() throws { try inner.clearAll() }
    func observeClears(_ handler: @escaping @MainActor (String?) -> Void) { inner.observeClears(handler) }
}
