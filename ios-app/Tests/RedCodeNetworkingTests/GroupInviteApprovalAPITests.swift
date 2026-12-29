import XCTest
@testable import RedCodeNetworking

/// 入群审核 / 管理员撤回 / 成员发起投票相关的网络层契约：请求构造与响应解析（含旧服务端兼容）。
final class GroupInviteApprovalAPITests: XCTestCase {
    private func client(_ transport: GroupExtrasTransport) -> RoomAPIClient {
        RoomAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))
    }

    private let approvalJSON = """
    {"id":"a1","room_id":"r1","inviter_id":"u1","inviter_username":"alice","inviter_nickname":"Alice",
     "invitee_id":"u2","invitee_username":"bob","invitee_nickname":null,"message":"hi","status":"pending",
     "reviewed_by":null,"reviewed_at":null,"reject_reason":null,"created_at":"2026-11-06T10:00:00Z"}
    """

    // MARK: - 设置

    func testSettingsCodecForInviteApprovalAndPollSwitches() throws {
        let full = try JSONDecoder().decode(
            GroupSettingsInfo.self,
            from: Data(#"{"room_id":"r","invite_requires_approval":true,"member_can_create_polls":true}"#.utf8)
        )
        XCTAssertTrue(full.inviteRequiresApproval)
        XCTAssertTrue(full.memberCanCreatePolls)
        let legacy = try JSONDecoder().decode(GroupSettingsInfo.self, from: Data(#"{"room_id":"r"}"#.utf8))
        XCTAssertFalse(legacy.inviteRequiresApproval, "旧服务端缺字段默认 false")
        XCTAssertFalse(legacy.memberCanCreatePolls, "旧服务端缺字段默认 false")

        let body = try JSONSerialization.jsonObject(
            with: JSONEncoder().encode(UpdateGroupSettingsRequest(inviteRequiresApproval: true, memberCanCreatePolls: false))
        ) as? [String: Any]
        XCTAssertEqual(body?["invite_requires_approval"] as? Bool, true)
        XCTAssertEqual(body?["member_can_create_polls"] as? Bool, false)
        XCTAssertEqual(body?.count, 2, "未设置的字段不应出现在请求体里")
    }

    // MARK: - 审核列表 / 批准 / 拒绝

    func testListInviteApprovalsRequestAndDecoding() async throws {
        let json = #"{"approvals":[\#(approvalJSON)]}"#
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let approvals = try await client(transport).listInviteApprovals(roomID: "r1", status: "pending", token: "t")

        let request = try await transport.requireRequest()
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/rooms/r1/invite-approvals?status=pending")
        XCTAssertEqual(approvals.count, 1)
        XCTAssertEqual(approvals[0].inviterDisplayName, "Alice")
        XCTAssertEqual(approvals[0].inviteeDisplayName, "bob", "无昵称回退用户名")
        XCTAssertEqual(approvals[0].status, .pending)
        XCTAssertEqual(approvals[0].message, "hi")
        XCTAssertNotNil(approvals[0].createdAt)
    }

    func testApproveAndRejectRequests() async throws {
        let responseJSON = """
        {"approval":\(approvalJSON.replacingOccurrences(of: "\"pending\"", with: "\"approved\"")),"invitation":null}
        """
        let approve = GroupExtrasTransport(data: Data(responseJSON.utf8), statusCode: 200)
        let approved = try await client(approve).approveInviteApproval(roomID: "r1", approvalID: "a1", token: "t")
        let approveRequest = try await approve.requireRequest()
        XCTAssertEqual(approveRequest.httpMethod, "POST")
        XCTAssertEqual(approveRequest.url?.path, "/rooms/r1/invite-approvals/a1/approve")
        XCTAssertEqual(approved.approval.status, .approved)
        XCTAssertNil(approved.invitation, "审核时被邀请者已在群内则 invitation 为 null")

        let rejectJSON = responseJSON.replacingOccurrences(of: "approved", with: "rejected")
        let reject = GroupExtrasTransport(data: Data(rejectJSON.utf8), statusCode: 200)
        let rejected = try await client(reject).rejectInviteApproval(
            roomID: "r1", approvalID: "a1", reason: "  不合适 ", token: "t"
        )
        let rejectRequest = try await reject.requireRequest()
        XCTAssertEqual(rejectRequest.url?.path, "/rooms/r1/invite-approvals/a1/reject")
        let body = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(rejectRequest.httpBody)) as? [String: Any])
        XCTAssertEqual(body["reason"] as? String, "不合适")
        XCTAssertEqual(rejected.approval.status, .rejected)

        // 空原因不带 reason 字段。
        let empty = GroupExtrasTransport(data: Data(rejectJSON.utf8), statusCode: 200)
        _ = try await client(empty).rejectInviteApproval(roomID: "r1", approvalID: "a1", reason: "   ", token: "t")
        let emptyRequest = try await empty.requireRequest()
        let emptyBody = try XCTUnwrap(JSONSerialization.jsonObject(with: try XCTUnwrap(emptyRequest.httpBody)) as? [String: Any])
        XCTAssertNil(emptyBody["reason"])
    }

    func testReviewForbiddenAndNotFoundSurfaceAsNetworkFailures() async {
        let forbidden = GroupExtrasTransport(
            data: Data(#"{"code":40301,"message":"只有群主和管理员可以审核入群邀请"}"#.utf8), statusCode: 403
        )
        do {
            _ = try await client(forbidden).approveInviteApproval(roomID: "r1", approvalID: "a1", token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
        } catch {
            XCTFail("unexpected \(error)")
        }
        let missing = GroupExtrasTransport(data: Data(#"{"message":"not found"}"#.utf8), statusCode: 404)
        do {
            _ = try await client(missing).rejectInviteApproval(roomID: "r1", approvalID: "a1", reason: nil, token: "t")
            XCTFail("expected failure")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .notFound)
        } catch {
            XCTFail("unexpected \(error)")
        }
    }

    func testUnknownApprovalStatusFallsBackToPending() throws {
        let approval = try JSONDecoder().decode(
            GroupInviteApproval.self,
            from: Data(#"{"id":"a","room_id":"r","inviter_id":"u1","invitee_id":"u2","status":"weird"}"#.utf8)
        )
        XCTAssertEqual(approval.status, .pending)
        XCTAssertEqual(approval.inviterDisplayName, "u1", "无昵称与用户名回退 ID")
    }

    // MARK: - 邀请响应

    func testCreateInvitationsDecodesPendingApprovalsAndSkipped() async throws {
        let json = """
        {"invitations":[],"pending_approvals":[\(approvalJSON)],
         "skipped":[{"user_id":"u3","reason":"already_member"},{"user_id":"u4","reason":"already_pending"}]}
        """
        let transport = GroupExtrasTransport(data: Data(json.utf8), statusCode: 200)
        let result = try await client(transport).createInvitations(
            roomID: "r1", userIDs: ["u2", "u3", "u4"], message: nil, token: "t"
        )
        XCTAssertTrue(result.invitations.isEmpty)
        XCTAssertEqual(result.pendingApprovals.map(\.id), ["a1"])
        XCTAssertEqual(result.skipped, [
            GroupInvitationSkip(userID: "u3", reason: "already_member"),
            GroupInvitationSkip(userID: "u4", reason: "already_pending"),
        ])
    }

    func testCreateInvitationsLegacyResponseWithoutNewFields() throws {
        let result = try JSONDecoder().decode(
            GroupInvitationsResult.self,
            from: Data(#"{"invitations":[{"id":"i1","room_id":"r1","inviter_id":"me","invitee_id":"u2","status":0}]}"#.utf8)
        )
        XCTAssertEqual(result.invitations.count, 1)
        XCTAssertTrue(result.pendingApprovals.isEmpty)
        XCTAssertTrue(result.skipped.isEmpty)
    }

    // MARK: - 消息撤回标记

    func testChatMessageDecodesRecalledByAdminWithDefaultFalse() throws {
        let recalled = try JSONDecoder().decode(
            ChatMessage.self,
            from: Data(#"{"id":"m1","room_id":"r","sender_id":"u","content":"","is_deleted":true,"recalled_by_admin":true}"#.utf8)
        )
        XCTAssertTrue(recalled.isDeleted)
        XCTAssertTrue(recalled.recalledByAdmin)
        let legacy = try JSONDecoder().decode(
            ChatMessage.self,
            from: Data(#"{"id":"m1","room_id":"r","sender_id":"u","content":"","is_deleted":true}"#.utf8)
        )
        XCTAssertFalse(legacy.recalledByAdmin, "缺字段按 false")
    }
}
