import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

private func pollFixture(count: Int = 1, selected: [String] = ["a"]) throws -> ChatPoll {
    try JSONDecoder().decode(ChatPoll.self, from: Data("""
    {"poll":{"id":"p","room_id":"r","creator_id":"u","question":"开会？","multiple":false,"closed_at":null},"options":[{"id":"a","label":"周一","position":0,"vote_count":\(count)},{"id":"b","label":"周二","position":1,"vote_count":0}],"my_option_ids":\(String(data: try JSONEncoder().encode(selected), encoding: .utf8)!)}
    """.utf8))
}
private actor PollServiceStub: PollAPIService {
    var response = try! pollFixture()
    var mode = MessageRuntimeSettings.defaults
    var failCreate = false
    var createCalls = 0
    var actions: [String] = []
    var hold = false
    var waiter: CheckedContinuation<ChatPoll, Never>?
    func setResponse(_ value: ChatPoll) { response = value }
    func setMode(_ value: MessageRuntimeSettings) { mode = value }
    func setFailCreate() { failCreate = true }
    func holdGet() { hold = true }
    func isWaiting() -> Bool { waiter != nil }
    func finishGet() { waiter?.resume(returning: response); waiter = nil }
    func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll {
        createCalls += 1
        if failCreate { throw NetworkFailure(kind: .timeout, message: "timeout") }
        return response
    }
    func get(id: String, token: String) async throws -> ChatPoll {
        getCalls += 1
        if hold { return await withCheckedContinuation { waiter = $0 } }
        return response
    }
    func vote(id: String, optionIDs: [String], token: String) { actions.append("vote:" + optionIDs.joined(separator: ",")) }
    func clear(id: String, token: String) { actions.append("clear") }
    func close(id: String, token: String) { actions.append("close") }
    var holdRuntimeCall = false
    var runtimeWaiter: CheckedContinuation<Void, Never>?
    var getCalls = 0
    func holdRuntime() { holdRuntimeCall = true }
    func isRuntimeWaiting() -> Bool { runtimeWaiter != nil }
    func finishRuntime() { holdRuntimeCall = false; runtimeWaiter?.resume(); runtimeWaiter = nil }
    func runtime() async -> MessageRuntimeSettings {
        if holdRuntimeCall { await withCheckedContinuation { runtimeWaiter = $0 } }
        return mode
    }
}

@MainActor final class PollControllerTests: XCTestCase {
    func testInitialChoiceBackgroundRefreshPreservesDraftAndOwnActionRestores() async throws {
        let api = PollServiceStub()
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await controller.load("p")
        XCTAssertEqual(controller.selected["p"], ["a"])
        controller.toggle("b", pollID: "p")
        await api.setResponse(try pollFixture(count: 2))
        await controller.load("p")
        XCTAssertEqual(controller.polls["p"]?.options[0].voteCount, 2)
        XCTAssertEqual(controller.selected["p"], ["b"])
        await api.setResponse(try pollFixture(selected: ["b"]))
        await controller.perform(.vote, id: "p")
        XCTAssertEqual(controller.selected["p"], ["b"])
        let actions = await api.actions
        XCTAssertEqual(actions, ["vote:b"])
        XCTAssertTrue(controller.busy.isEmpty)
    }
    func testIncompatibleRuntimeDisablesCreationAndFetching() async {
        let api = PollServiceStub()
        await api.setMode(MessageRuntimeSettings(serverStorageMode: "relay_only"))
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        XCTAssertFalse(controller.available)
        let result = await controller.create(question: "Q", options: ["A", "B"], multiple: false)
        XCTAssertFalse(result)
        let calls = await api.createCalls
        XCTAssertEqual(calls, 0)
    }
    func testReconnectRechecksRuntimeAndRecoversPreviouslyUnavailableCard() async {
        let api = PollServiceStub()
        await api.setMode(MessageRuntimeSettings(serverStorageMode: "relay_only"))
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await controller.load("p")
        XCTAssertTrue(controller.polls.isEmpty)
        await api.setMode(.defaults)
        await controller.refreshVisible()
        XCTAssertTrue(controller.available)
        XCTAssertNotNil(controller.polls["p"])
        await api.setMode(MessageRuntimeSettings(contentAuditMode: "e2ee"))
        await controller.refreshVisible()
        XCTAssertFalse(controller.available)
    }
    func testUncertainCreationCannotBeRetriedAndRequiresHistoryRefresh() async {
        let api = PollServiceStub()
        await api.setFailCreate()
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        let first = await controller.create(question: "Q", options: ["A", "B"], multiple: false)
        XCTAssertTrue(first)
        XCTAssertTrue(controller.createUncertain)
        let second = await controller.create(question: "Q", options: ["A", "B"], multiple: false)
        XCTAssertFalse(second)
        let calls = await api.createCalls
        XCTAssertEqual(calls, 1)
        controller.beginCreation()
        XCTAssertFalse(controller.createUncertain)
        XCTAssertNil(controller.createError)
        let nextIntent = await controller.create(question: "另一个问题", options: ["A", "B"], multiple: false)
        XCTAssertTrue(nextIntent)
        let nextCalls = await api.createCalls
        XCTAssertEqual(nextCalls, 2)
    }
    func testResetDiscardsLatePollResponse() async {
        let api = PollServiceStub()
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await api.holdGet()
        let task = Task { await controller.load("p") }
        while !(await api.isWaiting()) { await Task.yield() }
        controller.reset()
        await api.finishGet()
        await task.value
        XCTAssertTrue(controller.polls.isEmpty)
        XCTAssertTrue(controller.selected.isEmpty)
    }
    func testValidationPreventsInvalidCreateBeforeNetwork() async {
        let api = PollServiceStub()
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        let result = await controller.create(question: "Q", options: ["A", " "], multiple: false)
        XCTAssertFalse(result)
        XCTAssertNotNil(controller.createError)
        let calls = await api.createCalls
        XCTAssertEqual(calls, 0)
    }

    /// D2：再次进群时缓存里的卡片先于 configure 触发 load（roomID 已被 leaveRoom 清空），以前直接丢弃导致一直转圈。
    func testCardLoadBeforeConfigureIsReplayedAfterConfigure() async {
        let api = PollServiceStub()
        let controller = PollController(api: api)
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await controller.load("p")
        XCTAssertNotNil(controller.polls["p"])
        controller.reset() // leaveRoom
        await controller.load("p") // 缓存卡片在 configure 之前出现
        XCTAssertNil(controller.polls["p"])
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await controller.waitForPendingLoads()
        XCTAssertNotNil(controller.polls["p"])
        XCTAssertEqual(controller.selected["p"], ["a"])
    }

    /// D2：卡片 load 落在 configure 运行时检查的 await 期间（available 仍为 false），运行时就绪后必须补拉。
    func testCardLoadDuringRuntimeCheckIsReplayed() async {
        let api = PollServiceStub()
        await api.holdRuntime()
        let controller = PollController(api: api)
        let configure = Task { await controller.configure(roomID: "r", token: "t", userID: "u") }
        while !(await api.isRuntimeWaiting()) { await Task.yield() }
        await controller.load("p")
        XCTAssertNil(controller.polls["p"])
        await api.finishRuntime()
        await configure.value
        await controller.waitForPendingLoads()
        XCTAssertTrue(controller.available)
        XCTAssertNotNil(controller.polls["p"])
    }

    /// 不可用的运行时不补拉，也不发请求。
    func testUnavailableRuntimeDoesNotReplayPendingLoads() async {
        let api = PollServiceStub()
        await api.setMode(MessageRuntimeSettings(serverStorageMode: "relay_only"))
        let controller = PollController(api: api)
        await controller.load("p")
        await controller.configure(roomID: "r", token: "t", userID: "u")
        await controller.waitForPendingLoads()
        XCTAssertTrue(controller.polls.isEmpty)
        let calls = await api.getCalls
        XCTAssertEqual(calls, 0)
    }

    /// 补拉结果仍按房间校验：其它会话遗留的投票 ID 不会写进当前会话。
    func testReplayedLoadIgnoresPollFromAnotherRoom() async {
        let api = PollServiceStub()
        let controller = PollController(api: api)
        await controller.load("p")
        await controller.configure(roomID: "other", token: "t", userID: "u")
        await controller.waitForPendingLoads()
        XCTAssertTrue(controller.polls.isEmpty)
    }
}
