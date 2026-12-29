import XCTest
@testable import RedCodeNetworking

final class FriendRelationAPIClientTests: XCTestCase {
    func testFetchUserCardDecodesStrangerWithOutgoingPendingRequest() async throws {
        let transport = ScriptedHTTPTransport(responses: [
            .json("""
            {"id":"user-9","nickname":"Zed","username":"zed","avatar_url":"/users/user-9/avatar",
             "is_friend":false,"is_self":false,"has_pending_request":true,"pending_direction":"outgoing"}
            """),
        ])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let card = try await client.fetchUserCard(userID: "user-9", token: "tok")

        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/users/user-9/card")
        XCTAssertEqual(request.httpMethod, "GET")
        XCTAssertEqual(request.value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        XCTAssertEqual(card.displayName, "Zed")
        XCTAssertEqual(card.avatarURL, "/users/user-9/avatar")
        XCTAssertFalse(card.isFriend)
        XCTAssertTrue(card.hasPendingRequest)
        XCTAssertEqual(card.pendingDirection, .outgoing)
    }

    func testUserCardIgnoresDirectionWithoutPendingAndFallsBackToUsername() throws {
        let data = Data(#"{"id":"u1","nickname":" ","username":"alice","is_friend":true,"pending_direction":"incoming"}"#.utf8)
        let card = try JSONDecoder().decode(UserCard.self, from: data)
        XCTAssertEqual(card.displayName, "alice")
        XCTAssertTrue(card.isFriend)
        XCTAssertNil(card.pendingDirection)
        XCTAssertNil(card.avatarURL)
    }

    func testUpdateFriendRemarkPatchesTrimmedRemark() async throws {
        let transport = ScriptedHTTPTransport(responses: [.json(#"{"remark":"老王"}"#)])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let result = try await client.updateFriendRemark(friendUserID: "user-2", remark: "  老王 ", token: "tok")

        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/friends/user-2/remark")
        XCTAssertEqual(request.httpMethod, "PATCH")
        XCTAssertEqual(try bodyJSON(request)["remark"] as? String, "老王")
        XCTAssertEqual(result.remark, "老王")
    }

    func testBlankRemarkIsSentAsNullToClearIt() async throws {
        let transport = ScriptedHTTPTransport(responses: [.json(#"{"remark":null}"#)])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let result = try await client.updateFriendRemark(friendUserID: "user-2", remark: "   ", token: "tok")

        let body = try bodyJSON(try XCTUnwrap(transport.requests.first))
        XCTAssertTrue(body["remark"] is NSNull)
        XCTAssertNil(result.remark)
    }

    func testWithdrawFriendRequestPostsAndDecodesWithdrawnStatus() async throws {
        let transport = ScriptedHTTPTransport(responses: [
            .json("""
            {"id":"req-1","requester":{"id":"me","username":"me"},"addressee":{"id":"u2","username":"bob"},
             "status":"withdrawn","is_incoming":false}
            """),
        ])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        let info = try await client.withdrawFriendRequest(requestID: "req-1", token: "tok")

        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/friends/requests/req-1/withdraw")
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(info.status, .withdrawn)
        XCTAssertFalse(info.isIncoming)
    }

    func testBlockUserPostsUserID() async throws {
        let transport = ScriptedHTTPTransport(responses: [.json(#"{"success":true}"#)])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        try await client.blockUser(userID: " user-5 ", token: "tok")

        let request = try XCTUnwrap(transport.requests.first)
        XCTAssertEqual(request.url?.absoluteString, "http://127.0.0.1:8010/users/blocked")
        XCTAssertEqual(request.httpMethod, "POST")
        XCTAssertEqual(try bodyJSON(request)["user_id"] as? String, "user-5")
    }

    func testServerErrorsPropagateAsNetworkFailure() async {
        let transport = ScriptedHTTPTransport(responses: [.status(403, #"{"error":"操作被阻止：双方存在拉黑关系"}"#)])
        let client = FriendAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: transport))

        do {
            _ = try await client.withdrawFriendRequest(requestID: "req-1", token: "tok")
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .forbidden)
            XCTAssertEqual(failure.statusCode, 403)
        } catch {
            XCTFail("意外错误 \(error)")
        }
    }
}

final class ReportAPIClientTests: XCTestCase {
    private let payload = ReportAttachmentPayload(fileName: "a.png", contentType: "image/png", data: Data([1, 2, 3, 4]))

    func testUploadAttachmentRunsSignatureDirectUploadThenCommit() async throws {
        let api = ScriptedHTTPTransport(responses: [
            .json("""
            {"success":true,"message":"ok","key":"reports/u/1.png",
             "signature":{"url":"https://storage.example.test/put","method":"PUT","headers":{"x-amz":"1"},"key":"reports/u/1.png"}}
            """),
            .json(#"{"success":true,"message":"done"}"#),
        ])
        let direct = ScriptedHTTPTransport(responses: [.json("")])
        let client = ReportAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: api),
            directTransport: direct
        )

        let key = try await client.uploadAttachment(payload, token: "tok")

        XCTAssertEqual(key, "reports/u/1.png")
        XCTAssertEqual(api.requests.map { $0.url?.path }, ["/reports/attachments/signature", "/reports/attachments/commit"])
        let signatureBody = try bodyJSON(api.requests[0])
        XCTAssertEqual(signatureBody["content_type"] as? String, "image/png")
        XCTAssertEqual(signatureBody["file_size"] as? Int, 4)
        XCTAssertEqual(signatureBody["filename"] as? String, "a.png")
        let commitBody = try bodyJSON(api.requests[1])
        XCTAssertEqual(commitBody["key"] as? String, "reports/u/1.png")
        XCTAssertEqual(commitBody["file_size"] as? Int, 4)
        let put = try XCTUnwrap(direct.requests.first)
        XCTAssertEqual(put.httpMethod, "PUT")
        XCTAssertEqual(put.url?.absoluteString, "https://storage.example.test/put")
        XCTAssertEqual(put.value(forHTTPHeaderField: "x-amz"), "1")
        XCTAssertEqual(put.value(forHTTPHeaderField: "Content-Type"), "image/png")
        XCTAssertEqual(put.httpBody, Data([1, 2, 3, 4]))
    }

    func testSignatureRejectionStopsBeforeUpload() async {
        let api = ScriptedHTTPTransport(responses: [.json(#"{"success":false,"message":"截图大小超出限制"}"#)])
        let direct = ScriptedHTTPTransport(responses: [])
        let client = ReportAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: api),
            directTransport: direct
        )

        do {
            _ = try await client.uploadAttachment(payload, token: "tok")
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.message, "截图大小超出限制")
        } catch {
            XCTFail("意外错误 \(error)")
        }
        XCTAssertTrue(direct.requests.isEmpty)
        XCTAssertEqual(api.requests.count, 1)
    }

    func testDirectUploadFailureDoesNotCommit() async {
        let api = ScriptedHTTPTransport(responses: [
            .json(#"{"success":true,"key":"k1","signature":{"url":"https://s.example.test/p"}}"#),
        ])
        let direct = ScriptedHTTPTransport(responses: [.status(500, "boom")])
        let client = ReportAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: api),
            directTransport: direct
        )

        do {
            _ = try await client.uploadAttachment(payload, token: "tok")
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 500)
        } catch {
            XCTFail("意外错误 \(error)")
        }
        XCTAssertEqual(api.requests.count, 1, "直传失败后不应调用 commit")
    }

    func testMissingKeyAndEmptyFileAreRejected() async {
        let api = ScriptedHTTPTransport(responses: [
            .json(#"{"success":true,"signature":{"url":"https://s.example.test/p"}}"#),
        ])
        let client = ReportAPIClient(
            apiClient: APIClient(environment: .simulatorDevelopment(), transport: api),
            directTransport: ScriptedHTTPTransport(responses: [])
        )
        do {
            _ = try await client.uploadAttachment(payload, token: "tok")
            XCTFail("缺少 key 应当失败")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.kind, .decoding)
        } catch {
            XCTFail("意外错误 \(error)")
        }
        do {
            _ = try await client.uploadAttachment(
                ReportAttachmentPayload(fileName: "e.png", contentType: "image/png", data: Data()),
                token: "tok"
            )
            XCTFail("空文件应当失败")
        } catch {
            XCTAssertTrue(error is NetworkFailure)
        }
    }

    func testCreateReportBuildsBodyForUserAndRoomTargets() async throws {
        let api = ScriptedHTTPTransport(responses: [
            .json(#"{"success":true,"message":"举报已提交","report_id":"r1"}"#),
            .json(#"{"success":true,"message":"","report_id":"r2"}"#),
        ])
        let client = ReportAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: api))

        let message = try await client.createReport(
            targetType: .user, targetID: " user-1 ", content: "骚扰", attachmentKeys: ["k1"], token: "tok"
        )
        _ = try await client.createReport(
            targetType: .room, targetID: "room-1", content: "广告", attachmentKeys: ["k1", "k2"], token: "tok"
        )

        XCTAssertEqual(message, "举报已提交")
        XCTAssertEqual(api.requests.first?.url?.path, "/reports")
        let first = try bodyJSON(api.requests[0])
        XCTAssertEqual(first["target_type"] as? String, "user")
        XCTAssertEqual(first["target_id"] as? String, "user-1")
        XCTAssertEqual(first["content"] as? String, "骚扰")
        XCTAssertEqual(first["attachment_keys"] as? [String], ["k1"])
        let second = try bodyJSON(api.requests[1])
        XCTAssertEqual(second["target_type"] as? String, "room")
        XCTAssertEqual(second["attachment_keys"] as? [String], ["k1", "k2"])
    }

    func testCreateReportRejectedByServerSurfacesMessage() async {
        let api = ScriptedHTTPTransport(responses: [.status(400, #"{"error":"不能举报自己"}"#)])
        let client = ReportAPIClient(apiClient: APIClient(environment: .simulatorDevelopment(), transport: api))
        do {
            _ = try await client.createReport(
                targetType: .user, targetID: "me", content: "x", attachmentKeys: ["k"], token: "tok"
            )
            XCTFail("应当抛出错误")
        } catch let failure as NetworkFailure {
            XCTAssertEqual(failure.statusCode, 400)
            XCTAssertTrue(failure.message.contains("不能举报自己"))
        } catch {
            XCTFail("意外错误 \(error)")
        }
    }
}

// MARK: - 测试替身

private func bodyJSON(_ request: URLRequest) throws -> [String: Any] {
    let body = try XCTUnwrap(request.httpBody)
    return try XCTUnwrap(JSONSerialization.jsonObject(with: body) as? [String: Any])
}

private final class ScriptedHTTPTransport: HTTPTransport, @unchecked Sendable {
    enum Response {
        case json(String)
        case status(Int, String)
    }

    private let lock = NSLock()
    private var queue: [Response]
    private var recorded: [URLRequest] = []

    init(responses: [Response]) {
        queue = responses
    }

    var requests: [URLRequest] {
        lock.lock(); defer { lock.unlock() }
        return recorded
    }

    private func next(for request: URLRequest) -> Response {
        lock.lock(); defer { lock.unlock() }
        recorded.append(request)
        return queue.isEmpty ? Response.json("{}") : queue.removeFirst()
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        let response = next(for: request)
        let (body, status): (String, Int)
        switch response {
        case .json(let text): (body, status) = (text, 200)
        case .status(let code, let text): (body, status) = (text, code)
        }
        let http = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: "HTTP/1.1", headerFields: [:])!
        return (Data(body.utf8), http)
    }
}
