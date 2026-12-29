import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class GroupJoinControllerTests: XCTestCase {
    private let roomID = "0a1b2c3d-1111-4222-8333-444455556666"

    private func status(
        id: String? = nil,
        isMember: Bool = false,
        approval: Bool,
        request: JoinRequestStatus? = nil,
        roomType: String = "group"
    ) -> GroupJoinStatus {
        GroupJoinStatus(
            room: GroupJoinRoom(id: id ?? roomID, name: "产品群", description: "d", roomType: roomType),
            isMember: isMember,
            joinApprovalRequired: approval,
            request: request.map { GroupJoinRequest(id: "jr", roomID: id ?? roomID, applicantID: "me", status: $0) }
        )
    }

    private func make(
        extras: GroupExtrasBehavior = GroupExtrasBehavior(),
        room: GroupRoomBehavior = GroupRoomBehavior(),
        initialID: String? = nil
    ) -> (GroupJoinController, GroupRoomStub, GroupExtrasStub) {
        let roomStub = GroupRoomStub(room)
        let extrasStub = GroupExtrasStub(extras)
        let controller = GroupJoinController(rooms: roomStub, extras: extrasStub, initialGroupID: initialID ?? roomID)
        return (controller, roomStub, extrasStub)
    }

    func testInvalidGroupIDNeverCallsAPI() async {
        let (controller, _, extras) = make(initialID: "not-a-uuid")
        await controller.refreshStatus(token: "t")
        XCTAssertEqual(controller.error, .invalidID)
        XCTAssertNil(controller.status)
        let calls = await extras.calls
        XCTAssertTrue(calls.isEmpty)
        XCTAssertEqual(controller.error?.messageKey, "group_join_invalid_id")
    }

    func testRefreshStatusLoadsAndExposesPresentation() async {
        let (controller, _, extras) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: true)))
        await controller.refreshStatus(token: "t")
        XCTAssertEqual(controller.status?.room.name, "产品群")
        XCTAssertNil(controller.error)
        XCTAssertFalse(controller.isLoading)
        XCTAssertEqual(controller.presentation?.action, .apply)
        let calls = await extras.calls
        XCTAssertEqual(calls, ["fetchJoinStatus:\(roomID)"])
    }

    func testRefreshRejectsMismatchedRoomOrNonGroup() async {
        let (other, _, _) = make(extras: GroupExtrasBehavior(joinStatus: status(id: "another-room", approval: false)))
        await other.refreshStatus(token: "t")
        XCTAssertNil(other.status)
        XCTAssertEqual(other.error, .failed)

        let (notGroup, _, _) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: false, roomType: "private")))
        await notGroup.refreshStatus(token: "t")
        XCTAssertNil(notGroup.status)
        XCTAssertEqual(notGroup.error, .failed)
    }

    func testRefreshFailureIsClassified() async {
        let cases: [(NetworkFailure, GroupJoinError)] = [
            (NetworkFailure(kind: .offline, message: "x"), .connection),
            (NetworkFailure(kind: .timeout, message: "x"), .timeout),
            (NetworkFailure(kind: .server, message: "x", statusCode: 503), .unavailable),
            (NetworkFailure(kind: .notFound, message: "x", statusCode: 404), .failed),
        ]
        for (failure, expected) in cases {
            let (controller, _, _) = make(extras: GroupExtrasBehavior(joinStatusError: failure))
            await controller.refreshStatus(token: "t")
            XCTAssertEqual(controller.error, expected, "\(failure.kind)")
            XCTAssertNil(controller.status)
            XCTAssertFalse(controller.isLoading)
        }
        let (generic, _, _) = make(extras: GroupExtrasBehavior(joinStatusError: GroupStubError.boom))
        await generic.refreshStatus(token: "t")
        XCTAssertEqual(generic.error, .failed)
        XCTAssertEqual(GroupJoinError.connection.messageKey, "network_unstable")
        XCTAssertEqual(GroupJoinError.timeout.messageKey, "network_request_timeout")
    }

    func testEditingGroupIDDiscardsInFlightResponse() async {
        let (controller, _, _) = make(
            extras: GroupExtrasBehavior(joinStatus: status(approval: false), fetchDelayNanoseconds: 80_000_000)
        )
        let task = Task { await controller.refreshStatus(token: "t") }
        try? await Task.sleep(nanoseconds: 20_000_000)
        controller.setGroupID("1111aaaa-1111-4222-8333-444455556666")
        await task.value
        XCTAssertNil(controller.status, "旧群 ID 的响应不能覆盖新输入")
        XCTAssertEqual(controller.groupID, "1111aaaa-1111-4222-8333-444455556666")
        XCTAssertFalse(controller.isLoading)
    }

    func testSubmitRequestSendsTrimmedMessageCappedAt200() async {
        let request = GroupJoinRequest(id: "jr-new", roomID: roomID, applicantID: "me", status: .pending)
        let (controller, rooms, _) = make(
            extras: GroupExtrasBehavior(joinStatus: status(approval: true)),
            room: GroupRoomBehavior(createJoinRequestResult: request)
        )
        await controller.refreshStatus(token: "t")
        controller.setMessage("  " + String(repeating: "想", count: 300) + "  ")
        XCTAssertEqual(controller.message.count, GroupPresentation.joinMessageMaxLength)

        await controller.submitRequest(token: "t")
        XCTAssertEqual(controller.status?.request?.status, .pending)
        XCTAssertEqual(controller.presentation?.hint, .pending)
        XCTAssertFalse(controller.isSubmitting)
        let sent = await rooms.joinMessages
        XCTAssertEqual(sent.count, 1)
        XCTAssertEqual(sent.first??.count, 198, "首尾空白被裁掉，200 字上限先于裁剪生效")
    }

    func testSubmitRequestGuards() async {
        // 无需审批 / 已是成员 / 已有待处理或已通过申请：都不发请求。
        let scenarios: [GroupJoinStatus] = [
            status(approval: false),
            status(isMember: true, approval: true),
            status(approval: true, request: .pending),
            status(approval: true, request: .approved),
        ]
        for scenario in scenarios {
            let (controller, rooms, _) = make(extras: GroupExtrasBehavior(joinStatus: scenario))
            await controller.refreshStatus(token: "t")
            await controller.submitRequest(token: "t")
            let calls = await rooms.calls
            XCTAssertFalse(calls.contains("createJoinRequest"), "\(scenario)")
        }
        // 被拒后可以再次申请。
        let (rejected, rooms, _) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: true, request: .rejected)))
        await rejected.refreshStatus(token: "t")
        await rejected.submitRequest(token: "t")
        let calls = await rooms.calls
        XCTAssertTrue(calls.contains("createJoinRequest"))
    }

    func testSubmitRequestRejectsResponseForDifferentRoom() async {
        let foreign = GroupJoinRequest(id: "x", roomID: "other-room", applicantID: "me")
        let (controller, _, _) = make(
            extras: GroupExtrasBehavior(joinStatus: status(approval: true)),
            room: GroupRoomBehavior(createJoinRequestResult: foreign)
        )
        await controller.refreshStatus(token: "t")
        await controller.submitRequest(token: "t")
        XCTAssertEqual(controller.error, .failed)
        XCTAssertNil(controller.status?.request)
    }

    func testSubmitRequestFailureKeepsStatusAndClassifiesError() async {
        let (controller, _, _) = make(
            extras: GroupExtrasBehavior(joinStatus: status(approval: true)),
            room: GroupRoomBehavior(createJoinRequestError: NetworkFailure(kind: .timeout, message: "x"))
        )
        await controller.refreshStatus(token: "t")
        await controller.submitRequest(token: "t")
        XCTAssertEqual(controller.error, .timeout)
        XCTAssertNil(controller.status?.request)
        XCTAssertFalse(controller.isSubmitting)
    }

    func testJoinDirectlyWhenNoApprovalRequired() async {
        let (controller, _, extras) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: false)))
        await controller.refreshStatus(token: "t")
        await controller.performPrimaryAction(token: "t")
        XCTAssertEqual(controller.status?.isMember, true)
        XCTAssertEqual(controller.joinedRoomID, roomID)
        XCTAssertEqual(controller.presentation?.action, .openChat)
        let calls = await extras.calls
        XCTAssertTrue(calls.contains("joinGroup:\(roomID)"))
    }

    func testJoinRequiresApprovalWhenGroupIsReviewed() async {
        let (pending, _, pendingExtras) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: true, request: .pending)))
        await pending.refreshStatus(token: "t")
        await pending.join(token: "t")
        var calls = await pendingExtras.calls
        XCTAssertFalse(calls.contains { $0.hasPrefix("joinGroup") })

        let (approved, _, approvedExtras) = make(extras: GroupExtrasBehavior(joinStatus: status(approval: true, request: .approved)))
        await approved.refreshStatus(token: "t")
        XCTAssertEqual(approved.presentation?.action, .join)
        await approved.performPrimaryAction(token: "t")
        calls = await approvedExtras.calls
        XCTAssertTrue(calls.contains("joinGroup:\(roomID)"))
        XCTAssertEqual(approved.status?.isMember, true)
    }

    func testJoinFailureReportsBannedStyleErrorWithoutBecomingMember() async {
        let (controller, _, _) = make(
            extras: GroupExtrasBehavior(
                joinStatus: status(approval: false),
                joinError: NetworkFailure(kind: .forbidden, message: "You are banned from this group", statusCode: 403)
            )
        )
        await controller.refreshStatus(token: "t")
        await controller.join(token: "t")
        XCTAssertEqual(controller.error, .failed)
        XCTAssertEqual(controller.status?.isMember, false)
        XCTAssertNil(controller.joinedRoomID)
        XCTAssertFalse(controller.isSubmitting)
    }

    func testAlreadyMemberOpensChatWithoutAnyWrite() async {
        let (controller, rooms, extras) = make(extras: GroupExtrasBehavior(joinStatus: status(isMember: true, approval: true)))
        await controller.refreshStatus(token: "t")
        XCTAssertEqual(controller.presentation?.action, .openChat)
        await controller.performPrimaryAction(token: "t")
        await controller.join(token: "t")
        await controller.submitRequest(token: "t")
        let extraCalls = await extras.calls
        let roomCalls = await rooms.calls
        XCTAssertEqual(extraCalls.count, 1)
        XCTAssertFalse(roomCalls.contains("createJoinRequest"))
    }

    func testControllerFactoryBuildsJoinControllerFromManagementController() throws {
        let cache = GRDBGroupCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        let controller = GroupManagementController(api: GroupRoomStub(), cacheStore: cache, extras: GroupExtrasStub())
        XCTAssertEqual(controller.makeJoinController(initialGroupID: " \(roomID) ")?.groupID, roomID)
    }
}
