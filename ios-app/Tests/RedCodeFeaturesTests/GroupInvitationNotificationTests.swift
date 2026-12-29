import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

@MainActor
final class GroupInvitationNotificationTests: XCTestCase {
    override func tearDown() {
        RedCodeL10n.override = nil
        super.tearDown()
    }

    // MARK: 推送解析与路由

    func testInvitedGroupEventPayloadRoutesToGroupInvitations() throws {
        let payload = PushNotificationPayload(userInfo: [
            "type": "group_event", "event": "invited", "room_id": "r1", "room_name": "Team",
        ])
        XCTAssertEqual(payload.type, .groupEvent)
        XCTAssertEqual(payload.event, "invited")
        XCTAssertEqual(payload.roomName, "Team")
        XCTAssertEqual(PushNavigationDestination(payload: payload), .groupInvitations)
        XCTAssertEqual(PushNavigationDestination.groupInvitations.id, "group_invitations")
        // 字典往返不丢字段。
        XCTAssertEqual(PushNotificationPayload(dictionary: payload.dictionary), payload)
    }

    func testOtherGroupEventsKeepOpeningChatAndUnknownIsIgnored() {
        let other = PushNotificationPayload(dictionary: ["type": "group_event", "event": "member_joined", "room_id": "r1", "room_type": "group"])
        guard case .chat(let roomID, _, _, _)? = PushNavigationDestination(payload: other) else {
            return XCTFail("非 invited 的群事件应保持原有进入聊天行为")
        }
        XCTAssertEqual(roomID, "r1")
        XCTAssertNil(PushNavigationDestination(payload: PushNotificationPayload(dictionary: ["type": "whatever"])))
    }

    func testNavigationControllerPublishesGroupInvitationsDestination() {
        let navigation = NotificationNavigationController()
        navigation.receive(userInfo: ["type": "group_event", "event": "invited", "room_id": "r1"])
        XCTAssertEqual(navigation.consumePendingDestination(), .groupInvitations)
        XCTAssertNil(navigation.pendingDestination)
    }

    // MARK: Tab 总角标

    func testContactsBadgeIsFriendRequestsPlusGroupInvitations() {
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 0, pendingFriendRequests: 2, pendingGroupInvitations: 3), [.contacts: 5])
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 1, pendingFriendRequests: 0, pendingGroupInvitations: 4), [.chats: 1, .contacts: 4])
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 0, pendingFriendRequests: 0, pendingGroupInvitations: 0), [:])
        XCTAssertEqual(AppTab.badgeCounts(unreadMessages: 0, pendingFriendRequests: 2), [.contacts: 2])
    }

    func testContactsControllerCountsOnlyPendingGroupInvitationsAndKeepsCountOnFailure() async throws {
        let extras = GroupExtrasStub(GroupExtrasBehavior(invitations: [
            Self.invitation("a", .pending), Self.invitation("b", .pending), Self.invitation("c", .accepted),
        ]))
        let controller = try makeContacts(extras: extras)
        XCTAssertEqual(controller.pendingGroupInvitationCount, 0)
        await controller.refreshGroupInvitationBadge(token: "t")
        XCTAssertEqual(controller.pendingGroupInvitationCount, 2)

        let failing = GroupExtrasStub(GroupExtrasBehavior(invitationsError: NetworkFailure(kind: .unknown, message: "x")))
        let failingController = try makeContacts(extras: failing)
        await failingController.refreshGroupInvitationBadge(token: "t")
        XCTAssertEqual(failingController.pendingGroupInvitationCount, 0)
    }

    func testRefreshContactsAlsoRefreshesGroupInvitationBadge() async throws {
        let extras = GroupExtrasStub(GroupExtrasBehavior(invitations: [Self.invitation("a", .pending)]))
        let controller = try makeContacts(extras: extras)
        try await controller.refreshContacts(token: "t")
        XCTAssertEqual(controller.pendingGroupInvitationCount, 1)
    }

    // MARK: 实时事件

    func testGroupInvitationEventRefreshesBadgeAndAlertsOncePerInvitationID() async throws {
        let extras = GroupExtrasStub(GroupExtrasBehavior(invitations: [Self.invitation("inv-1", .pending)]))
        let contacts = try makeContacts(extras: extras)
        let notifier = GroupInvitationNotifier(contactsController: contacts, tokenProvider: { "t" })
        RedCodeL10n.override = .spanish

        await notifier.handle(Self.event(id: "inv-1"))
        XCTAssertEqual(contacts.pendingGroupInvitationCount, 1)
        XCTAssertEqual(notifier.banner?.id, "inv-1")
        XCTAssertEqual(notifier.banner?.text, "Ana te invitó al grupo Equipo")

        // 同一邀请再次到达：仍刷新列表，但不再次提醒。
        notifier.dismissBanner()
        let callsBefore = await extras.calls.count
        await notifier.handle(Self.event(id: "inv-1"))
        XCTAssertNil(notifier.banner)
        let callsAfter = await extras.calls.count
        XCTAssertEqual(callsAfter, callsBefore + 1)

        // 新的邀请再次提醒。
        await notifier.handle(Self.event(id: "inv-2"))
        XCTAssertEqual(notifier.banner?.id, "inv-2")
    }

    func testUnknownOrInvalidEventsAreIgnored() async throws {
        let extras = GroupExtrasStub(GroupExtrasBehavior(invitations: [Self.invitation("a", .pending)]))
        let contacts = try makeContacts(extras: extras)
        let notifier = GroupInvitationNotifier(contactsController: contacts, tokenProvider: { "t" })
        await notifier.handle(WebSocketServerEvent(type: "something_new", fields: ["invitation_id": .string("x")]))
        await notifier.handle(WebSocketServerEvent(type: "group_invitation", fields: [:]))
        XCTAssertNil(notifier.banner)
        XCTAssertEqual(contacts.pendingGroupInvitationCount, 0)
        let calls = await extras.calls
        XCTAssertTrue(calls.isEmpty)
    }

    func testBannerTextFallsBackWhenInviterOrRoomNameMissing() {
        // 语言切换入口隐藏时固定为西班牙语（默认语言）。
        let noInviter = GroupInvitationEvent(invitationID: "i", roomID: "r", roomName: "Team", inviterID: nil, inviterName: nil)
        XCTAssertEqual(noInviter.bannerText, "Te han invitado al grupo Team")
        let noRoom = GroupInvitationEvent(invitationID: "i", roomID: "r", roomName: nil, inviterID: nil, inviterName: "Ana")
        XCTAssertFalse(noRoom.bannerText.contains("(null)"))
        XCTAssertTrue(noRoom.bannerText.hasPrefix("Ana te invitó al grupo"))
    }

    // MARK: 本地化

    func testNotifyStringsExistInAllLanguagesWithConsistentPlaceholders() {
        let placeholders: [String: [String]] = [
            "group_invitation_notify_title": [],
            "group_invitation_notify_body": ["%1$@", "%2$@"],
            "group_invitation_notify_body_no_inviter": ["%1$@"],
        ]
        XCTAssertEqual(AppLanguage.allCases.count, 9)
        for language in AppLanguage.allCases {
            for (key, expected) in placeholders {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
                XCTAssertFalse(value.isEmpty)
                for token in expected {
                    XCTAssertEqual(value.components(separatedBy: token).count - 1, 1, "\(language) \(key) 占位符 \(token)")
                }
                XCTAssertEqual(value.components(separatedBy: "%").count - 1, expected.count, "\(language) \(key) 多余的 %")
            }
        }
        XCTAssertEqual(RedCodeL10n.string("group_invitation_notify_title", language: .spanish), "Invitación a un grupo")
        XCTAssertEqual(
            RedCodeL10n.format("group_invitation_notify_body", "Ana", "Equipo", language: .spanish),
            "Ana te invitó al grupo Equipo"
        )
    }

    // MARK: 辅助

    private func makeContacts(extras: GroupExtrasStub) throws -> ContactsController {
        ContactsController(
            api: MockFriendAPIService(),
            cacheStore: GRDBContactCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            groupInvitations: extras
        )
    }

    private static func invitation(_ id: String, _ status: GroupInvitationStatus) -> GroupInvitation {
        GroupInvitation(id: id, roomID: "room-\(id)", roomName: "Room \(id)", inviterID: "u1", inviteeID: "me", status: status)
    }

    static func event(id: String) -> WebSocketServerEvent {
        WebSocketServerEvent(type: "group_invitation", fields: [
            "invitation_id": .string(id), "room_id": .string("room-1"), "room_name": .string("Equipo"),
            "inviter_id": .string("u1"), "inviter_name": .string("Ana"),
        ])
    }
}
