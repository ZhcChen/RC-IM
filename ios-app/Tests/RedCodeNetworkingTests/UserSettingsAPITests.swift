import XCTest
@testable import RedCodeNetworking

private actor SettingsRecordingTransport: HTTPTransport {
    private var responses: [(Int, Data)]
    private(set) var requests: [URLRequest] = []

    init(_ responses: [(Int, String)]) {
        self.responses = responses.map { ($0.0, Data($0.1.utf8)) }
    }

    func data(for request: URLRequest) async throws -> (Data, HTTPURLResponse) {
        requests.append(request)
        let (status, data) = responses.isEmpty ? (200, Data("{}".utf8)) : responses.removeFirst()
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!
        return (data, response)
    }

    func recorded() -> [URLRequest] { requests }
}

/// 011 FR-024～026 用户设置接口与 FR-021 分组管理接口（契约 specs/011-client-v4/contracts/api-v4.md）。
final class UserSettingsAPITests: XCTestCase {
    private func apiClient(_ responses: [(Int, String)]) -> (APIClient, SettingsRecordingTransport) {
        let transport = SettingsRecordingTransport(responses)
        return (APIClient(environment: .simulatorDevelopment(), transport: transport), transport)
    }

    private func body(_ request: URLRequest) throws -> [String: Any] {
        try XCTUnwrap(JSONSerialization.jsonObject(with: XCTUnwrap(request.httpBody)) as? [String: Any])
    }

    // MARK: 用户设置

    func testEndpointsMatchServerRoutes() {
        XCTAssertEqual(UserSettingsEndpoint.settings.method, .get)
        XCTAssertEqual(UserSettingsEndpoint.settings.path, "/users/me/settings")
        XCTAssertEqual(UserSettingsEndpoint.update.method, .patch)
        XCTAssertEqual(UserSettingsEndpoint.update.path, "/users/me/settings")
        XCTAssertEqual(UserSettingsEndpoint.resetNotifications.method, .post)
        XCTAssertEqual(UserSettingsEndpoint.resetNotifications.path, "/users/me/settings/notifications/reset")
    }

    func testDecodesFullSettings() throws {
        let json = #"""
        {"last_seen_visibility":2,"phone_visibility":0,"friend_request_policy":1,"discoverable_by_phone":false,
         "read_receipts_enabled":false,"notify_private":false,"notify_group":true,"notify_show_preview":false,
         "link_preview_enabled":false,"updated_at":"2026-11-20T10:00:00.123456Z"}
        """#
        let settings = try JSONDecoder().decode(UserSettings.self, from: Data(json.utf8))
        XCTAssertEqual(settings.lastSeenVisibility, .nobody)
        XCTAssertEqual(settings.phoneVisibility, .everyone)
        XCTAssertEqual(settings.friendRequestPolicy, .friendsOfFriends)
        XCTAssertFalse(settings.discoverableByPhone)
        XCTAssertFalse(settings.readReceiptsEnabled)
        XCTAssertFalse(settings.notifyPrivate)
        XCTAssertTrue(settings.notifyGroup)
        XCTAssertFalse(settings.notifyShowPreview)
        XCTAssertFalse(settings.linkPreviewEnabled)
        XCTAssertNotNil(settings.updatedAt)
    }

    /// 缺行（服务端默认值、`updated_at = null`）、缺字段、越界取值、类型不对都回落默认。
    func testDecodingToleratesMissingAndInvalidFields() throws {
        let empty = try JSONDecoder().decode(UserSettings.self, from: Data("{}".utf8))
        XCTAssertEqual(empty, UserSettings.defaults)
        XCTAssertEqual(empty.phoneVisibility, .contacts, "手机号默认只对联系人可见")
        let odd = try JSONDecoder().decode(
            UserSettings.self,
            from: Data(#"{"last_seen_visibility":7,"phone_visibility":"2","notify_group":"no","updated_at":null,"extra":1}"#.utf8)
        )
        XCTAssertEqual(odd.lastSeenVisibility, .everyone)
        XCTAssertEqual(odd.phoneVisibility, .nobody)
        XCTAssertTrue(odd.notifyGroup)
        XCTAssertNil(odd.updatedAt)
    }

    func testPatchEncodesOnlyChangedFields() throws {
        let data = try JSONEncoder().encode(UserSettingsPatch(phoneVisibility: .nobody, readReceiptsEnabled: false))
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(Set(object.keys), ["phone_visibility", "read_receipts_enabled"])
        XCTAssertEqual(object["phone_visibility"] as? Int, 2)
        XCTAssertEqual(object["read_receipts_enabled"] as? Bool, false)
        XCTAssertTrue(UserSettingsPatch().isEmpty)
        XCTAssertFalse(UserSettingsPatch(notifyGroup: true).isEmpty)
    }

    func testClientSendsBearerAndPatchBody() async throws {
        let (client, transport) = apiClient([
            (200, #"{"notify_group":false,"updated_at":"2026-11-20T10:00:00Z"}"#),
            (200, #"{"notify_group":true,"updated_at":"2026-11-20T10:01:00Z"}"#),
            (200, #"{"notify_private":true,"rooms_reset":4,"updated_at":"2026-11-20T10:02:00Z"}"#),
        ])
        let api = UserSettingsAPIClient(apiClient: client)
        let fetched = try await api.fetchUserSettings(token: "tok")
        XCTAssertFalse(fetched.notifyGroup)
        let saved = try await api.updateUserSettings(UserSettingsPatch(notifyGroup: true), token: "tok")
        XCTAssertTrue(saved.notifyGroup)
        let reset = try await api.resetNotificationSettings(token: "tok")
        XCTAssertEqual(reset.roomsReset, 4)
        XCTAssertTrue(reset.settings.notifyPrivate)

        let requests = await transport.recorded()
        XCTAssertEqual(requests.map(\.httpMethod), ["GET", "PATCH", "POST"])
        XCTAssertEqual(requests.map { $0.url?.path }, ["/users/me/settings", "/users/me/settings", "/users/me/settings/notifications/reset"])
        XCTAssertEqual(requests[1].value(forHTTPHeaderField: "Authorization"), "Bearer tok")
        XCTAssertEqual(try body(requests[1]) as NSDictionary, ["notify_group": true] as NSDictionary)
    }

    func testV3ServerSurfacesMissingEndpointWithoutServerCode() async {
        let (client, _) = apiClient([(404, #"{"message":"Not Found"}"#)])
        do {
            _ = try await UserSettingsAPIClient(apiClient: client).fetchUserSettings(token: "tok")
            XCTFail("v3 服务端应抛错")
        } catch let failure as NetworkFailure {
            XCTAssertTrue(failure.isMissingEndpoint)
            XCTAssertNil(failure.serverCode)
        } catch {
            XCTFail("\(error)")
        }
    }

    // MARK: 分组管理

    func testFolderManagementRoutesAndBodies() async throws {
        let folder = #"{"id":"f1","name":"Trabajo","include_types":3,"position":0}"#
        let (client, transport) = apiClient([
            (200, folder),
            (200, folder),
            (200, #"{"id":"f1","name":"Trabajo","deleted_at":"2026-11-20T10:00:00Z"}"#),
            (200, #"{"folders":[{"id":"f2","name":"B","position":0},{"id":"f1","name":"A","position":1}]}"#),
        ])
        let api = ChatV4APIClient(apiClient: client)
        let draft = ChatFolderDraft(
            name: "  Trabajo ", emoji: nil, includeTypes: [.privateChats, .groups],
            includeRoomIDs: ["r1"], excludeFlags: [.archived], excludeRoomIDs: []
        )
        let created = try await api.createChatFolder(draft, token: "tok")
        XCTAssertEqual(created.includeTypes, [.privateChats, .groups])
        _ = try await api.updateChatFolder(id: "f1", draft: draft, token: "tok")
        let deleted = try await api.deleteChatFolder(id: "f1", token: "tok")
        XCTAssertTrue(deleted.isDeleted)
        let ordered = try await api.reorderChatFolders(ids: ["f2", "f1"], token: "tok")
        XCTAssertEqual(ordered.map(\.id), ["f2", "f1"])

        let requests = await transport.recorded()
        XCTAssertEqual(requests.map(\.httpMethod), ["POST", "PATCH", "DELETE", "PUT"])
        XCTAssertEqual(requests.map { $0.url?.path }, ["/chat-folders", "/chat-folders/f1", "/chat-folders/f1", "/chat-folders/order"])
        let createBody = try body(requests[0])
        XCTAssertEqual(createBody["name"] as? String, "Trabajo", "名称去掉首尾空白")
        XCTAssertNil(createBody["emoji"], "新建时没有图标就不发")
        XCTAssertEqual(createBody["include_types"] as? Int, 3)
        XCTAssertEqual(createBody["exclude_flags"] as? Int, 4)
        XCTAssertEqual(createBody["include_room_ids"] as? [String], ["r1"])
        XCTAssertEqual(createBody["exclude_room_ids"] as? [String], [])
        let updateBody = try body(requests[1])
        XCTAssertTrue(updateBody["emoji"] is NSNull, "编辑时清除图标发 null")
        XCTAssertEqual(try body(requests[3])["folder_ids"] as? [String], ["f2", "f1"])
    }

    func testFolderLimitErrorCode() {
        let failure = NetworkFailure(kind: .unknown, message: "x", statusCode: 422, serverCode: 50001)
        XCTAssertTrue(failure.isChatFolderLimitReached)
        XCTAssertFalse(NetworkFailure(kind: .unknown, message: "x", statusCode: 400, serverCode: 42201).isChatFolderLimitReached)
    }

    func testDraftFromFolderKeepsAllFields() {
        let folder = ChatFolder(
            id: "f", name: "A", emoji: "💼", includeTypes: [.unread], includeRoomIDs: ["r"],
            excludeFlags: [.muted], excludeRoomIDs: ["x"], position: 3
        )
        let draft = ChatFolderDraft(folder: folder)
        XCTAssertEqual(draft, ChatFolderDraft(
            name: "A", emoji: "💼", includeTypes: [.unread], includeRoomIDs: ["r"], excludeFlags: [.muted], excludeRoomIDs: ["x"]
        ))
    }
}
