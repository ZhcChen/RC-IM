import XCTest
@testable import RedCodeNetworking

final class GroupExtrasAPIClientTests: XCTestCase {
    private func client(_ transport: GroupExtrasTransport) -> RoomAPIClient {
        RoomAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
    }

    func testAnnouncementDecodesCamelCaseAndUsesPutForUpdate() async throws {
        let json = """
        {"roomId":"room-1","content":"明晚 8 点开会","createdBy":"u1","updatedBy":"u2",
         "createdAt":"2026-11-05T01:00:00+00:00","updatedAt":"2026-11-05T02:00:00.123Z"}
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let api = client(transport)

        let saved = try await api.updateAnnouncement(roomID: "room-1", content: "  明晚 8 点开会 ", token: "t")

        let request = try await transport.requireRequest()
        XCTAssertEqual(request.httpMethod, "PUT")
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/rooms/room-1/announcement")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any])
        XCTAssertEqual(body["content"] as? String, "明晚 8 点开会")
        XCTAssertEqual(saved.roomID, "room-1")
        XCTAssertEqual(saved.updatedBy, "u2")
        XCTAssertNotNil(saved.createdAt)
        XCTAssertNotNil(saved.updatedAt)
    }

    func testFetchAnnouncementReturnsNilOnlyForMissingAnnouncement404() async throws {
        let missing = GroupExtrasTransport(data: Data(#"{"error":"群公告不存在"}"#.utf8), statusCode: 404)
        let none = try await client(missing).fetchAnnouncement(roomID: "room-1", token: "t")
        XCTAssertNil(none)

        // 房间不存在的 404 不能被当成「没有公告」。
        let roomGone = GroupExtrasTransport(data: Data(#"{"error":"房间不存在"}"#.utf8), statusCode: 404)
        do {
            _ = try await client(roomGone).fetchAnnouncement(roomID: "room-1", token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .notFound)
        }

        let forbidden = GroupExtrasTransport(data: Data(#"{"error":"不是群成员，无法操作公告"}"#.utf8), statusCode: 403)
        do {
            _ = try await client(forbidden).fetchAnnouncement(roomID: "room-1", token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
        }
    }

    func testDeleteAnnouncementUsesDelete() async throws {
        let transport = GroupExtrasTransport(data: Data(#"{"success":true}"#.utf8), statusCode: 200)
        try await client(transport).deleteAnnouncement(roomID: "room-1", token: "t")
        let request = try await transport.requireRequest()
        XCTAssertEqual(request.httpMethod, "DELETE")
        XCTAssertEqual(request.url?.path, "/rooms/room-1/announcement")
    }

    func testDirectoryDecodesFavoritesAndFavoriteToggleMethods() async throws {
        let json = """
        [{"room_id":"r1","name":"产品群","member_count":12,"is_favorited":true,"favorited_at":"2026-11-05T01:00:00Z"},
         {"room_id":"r2","name":"闲聊","description":"d","avatar_object_key":"k","member_count":3,"is_favorited":false}]
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let entries = try await client(transport).listGroupDirectory(token: "t")
        XCTAssertEqual(entries.map(\.roomID), ["r1", "r2"])
        XCTAssertEqual(entries.map(\.isFavorited), [true, false])
        XCTAssertEqual(entries[0].memberCount, 12)
        XCTAssertNotNil(entries[0].favoritedAt)
        XCTAssertEqual(entries[1].avatarObjectKey, "k")
        let listRequest = try await transport.requireRequest()
        XCTAssertEqual(listRequest.url?.path, "/groups/directory")

        let favorite = GroupExtrasTransport(
            data: Data(#"{"room_id":"r2","is_favorited":true,"favorited_at":"2026-11-05T01:00:00Z"}"#.utf8), statusCode: 200
        )
        let on = try await client(favorite).setDirectoryFavorite(roomID: "r2", favorited: true, token: "t")
        XCTAssertTrue(on.isFavorited)
        let favoriteRequest = try await favorite.requireRequest()
        XCTAssertEqual(favoriteRequest.httpMethod, "POST")
        XCTAssertEqual(favoriteRequest.url?.path, "/rooms/r2/directory-favorite")

        let unfavorite = GroupExtrasTransport(data: Data(#"{"room_id":"r2","is_favorited":false}"#.utf8), statusCode: 200)
        let off = try await client(unfavorite).setDirectoryFavorite(roomID: "r2", favorited: false, token: "t")
        XCTAssertFalse(off.isFavorited)
        let unfavoriteRequest = try await unfavorite.requireRequest()
        XCTAssertEqual(unfavoriteRequest.httpMethod, "DELETE")
    }

    func testReceivedInvitationsDecodeNumericAndStringStatus() async throws {
        let json = """
        {"invitations":[
          {"id":"i1","room_id":"r1","room_name":"产品群","inviter_id":"u1","inviter_name":"Alice","invitee_id":"me",
           "message":"来吧","status":0,"invited_at":"2026-11-05T01:00:00Z","expires_at":"2026-11-12T01:00:00Z"},
          {"id":"i2","room_id":"r2","room_name":"闲聊","inviter_id":"u2","inviter_name":"Bob","invitee_id":"me","status":"Accepted"},
          {"id":"i3","room_id":"r3","inviter_id":"u3","invitee_id":"me","status":2},
          {"id":"i4","room_id":"r4","inviter_id":"u3","invitee_id":"me","status":"expired"}
        ]}
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let invitations = try await client(transport).listReceivedInvitations(status: "pending", token: "t")
        XCTAssertEqual(invitations.map(\.status), [.pending, .accepted, .declined, .expired])
        XCTAssertEqual(invitations[0].roomName, "产品群")
        XCTAssertEqual(invitations[0].inviterName, "Alice")
        XCTAssertNil(invitations[2].roomName)
        let request = try await transport.requireRequest()
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/group-invitations?status=pending")
    }

    func testCreateAndRespondInvitationRequests() async throws {
        let created = GroupExtrasTransport(
            data: Data(#"{"invitations":[{"id":"i1","room_id":"r1","inviter_id":"me","invitee_id":"u2","status":0}]}"#.utf8),
            statusCode: 200
        )
        let result = try await client(created).createInvitations(
            roomID: "r1", userIDs: [" u2 ", "u2", "", "u3"], message: "  欢迎 ", token: "t"
        )
        XCTAssertEqual(result.invitations.count, 1)
        XCTAssertTrue(result.pendingApprovals.isEmpty, "旧响应缺字段按空数组")
        XCTAssertTrue(result.skipped.isEmpty)
        let createRequest = try await created.requireRequest()
        XCTAssertEqual(createRequest.url?.path, "/rooms/r1/invitations")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(createRequest.httpBody)) as? [String: Any])
        XCTAssertEqual(body["user_ids"] as? [String], ["u2", "u3"])
        XCTAssertEqual(body["message"] as? String, "欢迎")

        for (accepted, expected) in [(true, "accepted"), (false, "declined")] {
            let respond = GroupExtrasTransport(data: Data(), statusCode: 204)
            try await client(respond).respondToInvitation(roomID: "r1", invitationID: "i1", accepted: accepted, token: "t")
            let request = try await respond.requireRequest()
            XCTAssertEqual(request.httpMethod, "PATCH")
            XCTAssertEqual(request.url?.path, "/rooms/r1/invitations/i1/respond")
            let payload = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any])
            XCTAssertEqual(payload["status"] as? String, expected)
        }
    }

    func testRespondFailureSurfacesServerError() async {
        let transport = GroupExtrasTransport(data: Data(#"{"error":"Invitation not found or already responded"}"#.utf8), statusCode: 404)
        do {
            try await client(transport).respondToInvitation(roomID: "r1", invitationID: "i1", accepted: true, token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 404)
            XCTAssertTrue(failure.message.contains("already responded"))
        } catch {
            XCTFail("unexpected \(error)")
        }
    }

    func testJoinStatusAndJoinRequests() async throws {
        let json = """
        {"room":{"id":"r1","name":"产品群","description":"d","room_type":"group"},
         "is_member":false,"join_approval_required":true,
         "request":{"id":"jr1","room_id":"r1","applicant_id":"me","status":"approved","created_at":"2026-11-05T01:00:00Z"}}
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let status = try await client(transport).fetchJoinStatus(roomID: "r1", token: "t")
        XCTAssertEqual(status.room.name, "产品群")
        XCTAssertFalse(status.isMember)
        XCTAssertTrue(status.joinApprovalRequired)
        XCTAssertEqual(status.request?.status, .approved)
        let statusRequest = try await transport.requireRequest()
        XCTAssertEqual(statusRequest.url?.path, "/rooms/r1/join-status")

        let join = GroupExtrasTransport(data: Data(#"{"ok":true}"#.utf8), statusCode: 200)
        try await client(join).joinGroup(roomID: "r1", token: "t")
        let joinRequest = try await join.requireRequest()
        XCTAssertEqual(joinRequest.httpMethod, "POST")
        XCTAssertEqual(joinRequest.url?.path, "/rooms/r1/join")

        let banned = GroupExtrasTransport(data: Data(#"{"error":"You are banned from this group"}"#.utf8), statusCode: 403)
        do {
            try await client(banned).joinGroup(roomID: "r1", token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
        }
    }

    func testBanAndUnbanRequests() async throws {
        let ban = GroupExtrasTransport(data: Data(), statusCode: 204)
        try await client(ban).banUser(roomID: "r1", userID: " u2 ", reason: "  ", durationDays: 0, token: "t")
        let banRequest = try await ban.requireRequest()
        XCTAssertEqual(banRequest.httpMethod, "POST")
        XCTAssertEqual(banRequest.url?.path, "/rooms/r1/bans")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(banRequest.httpBody)) as? [String: Any])
        XCTAssertEqual(body["user_id"] as? String, "u2")
        XCTAssertNil(body["reason"], "空白原因不编码")
        XCTAssertNil(body["duration_days"], "非正天数视为永久，不编码")

        let timed = GroupExtrasTransport(data: Data(), statusCode: 204)
        try await client(timed).banUser(roomID: "r1", userID: "u2", reason: "广告", durationDays: 7, token: "t")
        let timedRequest = try await timed.requireRequest()
        let timedBody = try XCTUnwrap(JSONSerialization.jsonObject(
            with: try XCTUnwrap(timedRequest.httpBody)
        ) as? [String: Any])
        XCTAssertEqual(timedBody["reason"] as? String, "广告")
        XCTAssertEqual(timedBody["duration_days"] as? Int, 7)

        let unban = GroupExtrasTransport(data: Data(), statusCode: 204)
        try await client(unban).unbanUser(roomID: "r1", userID: "u2", token: "t")
        let unbanRequest = try await unban.requireRequest()
        XCTAssertEqual(unbanRequest.httpMethod, "DELETE")
        XCTAssertEqual(unbanRequest.url?.path, "/rooms/r1/bans/u2")
        XCTAssertNil(unbanRequest.httpBody)
    }

    func testBanFailureSurfacesServerReason() async throws {
        let protected = GroupExtrasTransport(data: Data(#"{"error":"不能封禁群主或管理员"}"#.utf8), statusCode: 403)
        do {
            try await client(protected).banUser(roomID: "r1", userID: "u2", reason: nil, durationDays: nil, token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
            XCTAssertTrue(failure.message.contains("不能封禁群主或管理员"))
        }
        let notBanned = GroupExtrasTransport(data: Data(#"{"error":"User is not banned"}"#.utf8), statusCode: 404)
        do {
            try await client(notBanned).unbanUser(roomID: "r1", userID: "u2", token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .notFound)
        }
    }

    func testListBansDecodesPageAndSendsPagingQuery() async throws {
        let json = """
        {"bans":[
          {"user_id":"u2","username":"alice","nickname":"Alice","avatar_url":null,"avatar_object_key":"avatars/u2",
           "banned_by":"u1","banned_by_username":"owner","banned_by_nickname":"群主","reason":"广告",
           "banned_at":"2026-12-09T10:00:00Z","expires_at":null},
          {"user_id":"u3","username":"bob","nickname":"  ","banned_by":"u1","banned_by_username":"owner",
           "banned_at":"2026-12-09T09:00:00.500Z","expires_at":"2027-01-01T00:00:00Z"}
        ],"total":7,"next_cursor":"abc","has_more":true}
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let page = try await client(transport).listBans(roomID: "r1", limit: 50, cursor: "c0", token: "t")

        let request = try await transport.requireRequest()
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.url?.path, "/rooms/r1/bans")
        let query = Set((URLComponents(url: try XCTUnwrap(request.url), resolvingAgainstBaseURL: false)?.queryItems ?? []).map { "\($0.name)=\($0.value ?? "")" })
        XCTAssertEqual(query, ["limit=50", "cursor=c0"])
        XCTAssertEqual(page.total, 7)
        XCTAssertEqual(page.nextCursor, "abc")
        XCTAssertTrue(page.hasMore)
        XCTAssertEqual(page.bans.count, 2)
        let first = page.bans[0]
        XCTAssertEqual(first.userID, "u2")
        XCTAssertEqual(first.displayName, "Alice")
        XCTAssertEqual(first.operatorName, "群主")
        XCTAssertEqual(first.reason, "广告")
        XCTAssertEqual(first.avatarObjectKey, "avatars/u2")
        XCTAssertNotNil(first.bannedAt)
        XCTAssertTrue(first.isPermanent)
        let second = page.bans[1]
        XCTAssertEqual(second.displayName, "bob")
        XCTAssertEqual(second.operatorName, "owner")
        XCTAssertNil(second.reason)
        XCTAssertFalse(second.isPermanent)
        XCTAssertNotNil(second.bannedAt)
    }

    func testListBansEmptyPageAndDefaultQuery() async throws {
        let transport = GroupExtrasTransport(
            data: Data(#"{"bans":[],"total":0,"next_cursor":null,"has_more":false}"#.utf8), statusCode: 200
        )
        let page = try await client(transport).listBans(roomID: "r1", limit: nil, cursor: nil, token: "t")
        let request = try await transport.requireRequest()
        XCTAssertNil(request.url?.query)
        XCTAssertTrue(page.bans.isEmpty)
        XCTAssertEqual(page.total, 0)
        XCTAssertNil(page.nextCursor)
        XCTAssertFalse(page.hasMore)
    }

    func testListBansForbiddenForPlainMembers() async throws {
        let transport = GroupExtrasTransport(data: Data(#"{"error":"Only owner or admin can view bans"}"#.utf8), statusCode: 403)
        do {
            _ = try await client(transport).listBans(roomID: "r1", limit: 50, cursor: nil, token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
            XCTAssertEqual(failure.statusCode, 403)
        }
    }

    func testBanListEndpointClampsLimit() {
        XCTAssertEqual(GroupExtrasAPIEndpoint.banList(roomID: "r", limit: 500, cursor: nil).queryItems.first?.value, "100")
        XCTAssertEqual(GroupExtrasAPIEndpoint.banList(roomID: "r", limit: 0, cursor: "").queryItems.map(\.name), ["limit"])
    }

    func testTransferOwnerAndRuleOrderRequests() async throws {
        let transfer = GroupExtrasTransport(data: Data(#"{"room_id":"r1","owner_id":"u2"}"#.utf8), statusCode: 200)
        let result = try await client(transfer).transferOwner(roomID: "r1", newOwnerID: " u2 ", token: "t")
        XCTAssertEqual(result, TransferRoomOwnerResult(roomID: "r1", ownerID: "u2"))
        let transferRequest = try await transfer.requireRequest()
        XCTAssertEqual(transferRequest.url?.path, "/rooms/r1/transfer")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(transferRequest.httpBody)) as? [String: Any])
        XCTAssertEqual(body["new_owner_id"] as? String, "u2")

        let rule = GroupExtrasTransport(
            data: Data(#"{"rule":{"id":"ru1","room_id":"r1","title":"t","content":"c","creator_id":"u1","order_index":2,"is_active":true}}"#.utf8),
            statusCode: 200
        )
        let updated = try await client(rule).updateRuleOrder(roomID: "r1", ruleID: "ru1", orderIndex: 2, token: "t")
        XCTAssertEqual(updated.orderIndex, 2)
        let ruleRequest = try await rule.requireRequest()
        XCTAssertEqual(ruleRequest.httpMethod, "PATCH")
        XCTAssertEqual(ruleRequest.url?.path, "/rooms/r1/rules/ru1")
        let ruleBody = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(ruleRequest.httpBody)) as? [String: Any])
        XCTAssertEqual(ruleBody["order_index"] as? Int, 2)
    }

    func testUpdateRoomKeepsEmptyDescriptionSoItCanBeCleared() async throws {
        let transport = GroupExtrasTransport(
            data: Data(#"{"success":true,"message":"ok","room":{"id":"r1","name":"N","room_type":"group"}}"#.utf8),
            statusCode: 200
        )
        _ = try await client(transport).updateRoom(roomID: "r1", name: "N", description: "   ", token: "t")
        let request = try await transport.requireRequest()
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(request.httpBody)) as? [String: Any])
        XCTAssertEqual(body["name"] as? String, "N")
        XCTAssertEqual(body["description"] as? String, "")
    }
}

actor GroupExtrasTransport: HTTPTransport {
    private let data: Data
    private let statusCode: Int
    private(set) var lastRequest: URLRequest?

    init(data: Data, statusCode: Int) {
        self.data = data
        self.statusCode = statusCode
    }

    func requireRequest() throws -> URLRequest {
        guard let lastRequest else { throw URLError(.badURL) }
        return lastRequest
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        lastRequest = request
        let response = HTTPURLResponse(
            url: request.url!, statusCode: statusCode, httpVersion: "HTTP/1.1", headerFields: [:]
        )!
        return (data, response)
    }
}
