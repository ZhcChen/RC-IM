import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

@MainActor
final class GroupBanListControllerTests: XCTestCase {
    private func ban(_ id: String, nickname: String? = nil, expires: Date? = nil) -> GroupBan {
        GroupBan(userID: id, username: "user-\(id)", nickname: nickname, bannedBy: "owner", expiresAt: expires)
    }

    private func makeController(
        _ behavior: GroupExtrasBehavior
    ) -> (GroupBanListController, GroupExtrasStub) {
        let stub = GroupExtrasStub(behavior)
        return (GroupBanListController(roomID: "room-1", extras: stub), stub)
    }

    private func twoPages() -> [GroupBanPage] {
        [
            GroupBanPage(bans: [ban("a"), ban("b")], total: 3, nextCursor: "p1", hasMore: true),
            GroupBanPage(bans: [ban("c")], total: 3, nextCursor: nil, hasMore: false),
        ]
    }

    func testLoadAndLoadMorePaginateUntilExhausted() async throws {
        let (controller, stub) = makeController(GroupExtrasBehavior(banPages: twoPages()))

        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .loaded)
        XCTAssertEqual(controller.bans.map(\.userID), ["a", "b"])
        XCTAssertEqual(controller.total, 3)
        XCTAssertTrue(controller.hasMore)

        await controller.loadMore(token: "t")
        XCTAssertEqual(controller.bans.map(\.userID), ["a", "b", "c"])
        XCTAssertFalse(controller.hasMore)

        // 已到末页：再触发不发请求。
        await controller.loadMore(token: "t")
        let calls = await stub.calls
        XCTAssertEqual(calls, ["listBans:-:50", "listBans:p1:50"])
    }

    func testLoadMoreDeduplicatesAndRetriesAfterFailure() async throws {
        let pages = [
            GroupBanPage(bans: [ban("a")], total: 2, nextCursor: "p1", hasMore: true),
            GroupBanPage(bans: [ban("a"), ban("b")], total: 2, nextCursor: nil, hasMore: false),
        ]
        let (controller, stub) = makeController(GroupExtrasBehavior(banPages: pages))
        await controller.load(token: "t")

        await stub.setListBansError(NetworkFailure(kind: .offline, message: "offline"))
        await controller.loadMore(token: "t")
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertEqual(controller.bans.map(\.userID), ["a"])
        XCTAssertTrue(controller.hasMore, "失败后保留游标以便重试")
        XCTAssertFalse(controller.isLoadingMore)

        await stub.setListBansError(nil)
        await controller.loadMore(token: "t")
        XCTAssertNil(controller.errorMessage)
        XCTAssertEqual(controller.bans.map(\.userID), ["a", "b"], "跨页重复的用户只保留一份")
    }

    func testEmptyList() async throws {
        let (controller, _) = makeController(GroupExtrasBehavior(banPages: [GroupBanPage(bans: [])]))
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .loaded)
        XCTAssertTrue(controller.bans.isEmpty)
        XCTAssertEqual(controller.total, 0)
        XCTAssertFalse(controller.hasMore)
    }

    func testLoadForbiddenShowsReadableFailure() async throws {
        let forbidden = NetworkFailure(kind: .forbidden, message: "Only owner or admin can view bans", statusCode: 403)
        let (controller, _) = makeController(GroupExtrasBehavior(listBansError: forbidden))
        await controller.load(token: "t")
        guard case let .failed(message) = controller.phase else { return XCTFail("expected failed, got \(controller.phase)") }
        XCTAssertFalse(message.isEmpty)
        XCTAssertTrue(controller.bans.isEmpty)
    }

    func testLoadNetworkFailureThenRetrySucceeds() async throws {
        let (controller, stub) = makeController(GroupExtrasBehavior(
            banPages: twoPages(), listBansError: NetworkFailure(kind: .offline, message: "offline")
        ))
        await controller.load(token: "t")
        guard case .failed = controller.phase else { return XCTFail("expected failed") }

        await stub.setListBansError(nil)
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .loaded)
        XCTAssertEqual(controller.bans.count, 2)
    }

    func testReloadFailureKeepsExistingRows() async throws {
        let (controller, stub) = makeController(GroupExtrasBehavior(banPages: twoPages()))
        await controller.load(token: "t")
        await stub.setListBansError(NetworkFailure(kind: .offline, message: "offline"))
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .loaded)
        XCTAssertEqual(controller.bans.count, 2)
        XCTAssertNotNil(controller.errorMessage)
    }

    func testUnbanSuccessRemovesRowAndDecrementsTotal() async throws {
        let (controller, stub) = makeController(GroupExtrasBehavior(banPages: twoPages()))
        await controller.load(token: "t")

        let removed = await controller.unban(userID: "a", token: "t")

        XCTAssertTrue(removed)
        XCTAssertEqual(controller.bans.map(\.userID), ["b"])
        XCTAssertEqual(controller.total, 2)
        XCTAssertNotNil(controller.toast)
        XCTAssertNil(controller.errorMessage)
        XCTAssertNil(controller.busyUserID)
        let calls = await stub.calls
        XCTAssertEqual(calls, ["listBans:-:50", "unban:a"])
    }

    func testUnban404TreatedAsAlreadyLiftedAndRefreshes() async throws {
        let notBanned = NetworkFailure(kind: .notFound, message: "User is not banned", statusCode: 404)
        let (controller, stub) = makeController(GroupExtrasBehavior(unbanError: notBanned, banPages: twoPages()))
        await controller.load(token: "t")

        let removed = await controller.unban(userID: "a", token: "t")

        XCTAssertTrue(removed)
        XCTAssertNil(controller.errorMessage)
        XCTAssertNotNil(controller.toast)
        let calls = await stub.calls
        XCTAssertEqual(calls, ["listBans:-:50", "unban:a", "listBans:-:50"], "404 后重读第一页")
    }

    func testUnbanNetworkFailureKeepsRowAndReportsError() async throws {
        let (controller, _) = makeController(GroupExtrasBehavior(
            unbanError: NetworkFailure(kind: .offline, message: "offline"), banPages: twoPages()
        ))
        await controller.load(token: "t")

        let removed = await controller.unban(userID: "a", token: "t")

        XCTAssertFalse(removed)
        XCTAssertEqual(controller.bans.map(\.userID), ["a", "b"])
        XCTAssertEqual(controller.total, 3)
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertNil(controller.toast)
        XCTAssertNil(controller.busyUserID)
    }

    func testUnbanForbiddenKeepsRowAndReportsError() async throws {
        let forbidden = NetworkFailure(kind: .forbidden, message: "forbidden", statusCode: 403)
        let (controller, _) = makeController(GroupExtrasBehavior(unbanError: forbidden, banPages: twoPages()))
        await controller.load(token: "t")

        let removed = await controller.unban(userID: "b", token: "t")

        XCTAssertFalse(removed)
        XCTAssertEqual(controller.bans.count, 2)
        XCTAssertNotNil(controller.errorMessage)
    }

    func testBanItemPresentation() throws {
        // 展示模型：永久 / 限期、原因与操作者拼装。
        let permanent = V4GroupBanItem(GroupBan(userID: "u", username: "u", nickname: "Ann", reason: " 广告 "))
        XCTAssertTrue(permanent.isPermanent)
        XCTAssertEqual(permanent.name, "Ann")
        XCTAssertNotNil(permanent.reason)
        let timed = V4GroupBanItem(GroupBan(userID: "v", username: "v", expiresAt: Date(timeIntervalSince1970: 1_800_000_000)))
        XCTAssertFalse(timed.isPermanent)
        XCTAssertNil(timed.reason)
        XCTAssertNotEqual(timed.expiry, permanent.expiry)
    }
}
