import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

final class GroupAnnouncementSystemNoticeTests: XCTestCase {
    private func systemMessage(_ content: String, extraJSON: String?) throws -> ChatMessage {
        let extra = extraJSON.map { ",\"extra\":\($0)" } ?? ""
        let json = """
        {"id":"m1","room_id":"r1","sender_id":"u1","sender_username":"ana","content":\(try jsonString(content)),
         "message_type":"system","created_at":"2026-11-21T10:00:00Z",
         "parts":[{"position":0,"part_type":"text","text":\(try jsonString(content))\(extra)}]}
        """
        return try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
    }

    private func jsonString(_ text: String) throws -> String {
        String(data: try JSONEncoder().encode(text), encoding: .utf8)!
    }

    private let updatedExtra = #"{"system_event":"group_announcement","action":"updated","actor_id":"a-1"}"#
    private let deletedExtra = #"{"system_event":"group_announcement","action":"deleted","actor_id":"a-1"}"#

    // MARK: 识别

    func testRecognizesUpdatedFromExtraAndDecodesActor() throws {
        let message = try systemMessage("Ana López actualizó el anuncio del grupo", extraJSON: updatedExtra)
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(message))
        XCTAssertEqual(notice.action, .updated)
        XCTAssertEqual(notice.actorName, "Ana López")
        XCTAssertEqual(notice.actorID, "a-1")
        XCTAssertTrue(notice.offersViewAction)
    }

    func testRecognizesDeletedFromExtraWithoutViewAction() throws {
        let message = try systemMessage("Ana eliminó el anuncio del grupo", extraJSON: deletedExtra)
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(message))
        XCTAssertEqual(notice.action, .deleted)
        XCTAssertFalse(notice.offersViewAction)
    }

    func testFallsBackToTextPatternWithoutExtra() throws {
        let updated = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(
            try systemMessage("Marco Díaz actualizó el anuncio del grupo", extraJSON: nil)))
        XCTAssertEqual(updated.action, .updated)
        XCTAssertEqual(updated.actorName, "Marco Díaz")
        XCTAssertNil(updated.actorID)
        let deleted = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(
            try systemMessage("Marco Díaz eliminó el anuncio del grupo", extraJSON: nil)))
        XCTAssertEqual(deleted.action, .deleted)
    }

    func testNonMatchingTextAndOtherEventsAreNotRecognized() throws {
        for text in ["Hola", "actualizó el anuncio del grupo", " actualizó el anuncio del grupo", "Ana actualizó el anuncio"] {
            XCTAssertNil(GroupAnnouncementSystemNotice.parse(try systemMessage(text, extraJSON: nil)), text)
        }
        let other = try systemMessage("Ana actualizó el anuncio del grupo",
                                      extraJSON: #"{"system_event":"member_joined","action":"updated"}"#)
        XCTAssertNil(GroupAnnouncementSystemNotice.parse(other))
    }

    func testOnlySystemMessagesAreRecognizedInBubble() throws {
        let text = ChatMessage(id: "t", roomID: "r", senderID: "u", senderName: "u",
                               content: "Ana actualizó el anuncio del grupo", messageType: .text, timestamp: Date())
        XCTAssertNil(GroupAnnouncementSystemNotice.parse(text))
    }

    func testUnknownActionKeepsRawText() throws {
        let message = try systemMessage("Ana fijó el anuncio del grupo",
                                        extraJSON: #"{"system_event":"group_announcement","action":"pinned","actor_id":"a"}"#)
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(message))
        XCTAssertNil(notice.action)
        XCTAssertFalse(notice.offersViewAction)
        for language in AppLanguage.allCases {
            XCTAssertEqual(notice.localizedText(language: language), "Ana fijó el anuncio del grupo")
        }
    }

    func testExtraWithUnexpectedTextKeepsRawTextButKeepsAction() throws {
        let message = try systemMessage("El anuncio cambió", extraJSON: updatedExtra)
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(message))
        XCTAssertEqual(notice.action, .updated)
        XCTAssertNil(notice.actorName)
        XCTAssertEqual(notice.localizedText(language: .english), "El anuncio cambió")
        XCTAssertTrue(notice.offersViewAction)
    }

    func testMalformedExtraFieldsDoNotBreakMessageDecoding() throws {
        let message = try systemMessage("Ana actualizó el anuncio del grupo",
                                        extraJSON: #"{"system_event":42,"action":["x"],"poll_id":null}"#)
        XCTAssertEqual(message.content, "Ana actualizó el anuncio del grupo")
        // extra 字段无效时按正文句式回退识别。
        XCTAssertEqual(GroupAnnouncementSystemNotice.parse(message)?.action, .updated)
    }

    func testExtraSurvivesCacheEncodingRoundTrip() throws {
        let message = try systemMessage("Ana actualizó el anuncio del grupo", extraJSON: updatedExtra)
        let data = try JSONEncoder().encode(message.parts)
        let parts = try JSONDecoder().decode([ChatMessagePart].self, from: data)
        XCTAssertEqual(parts.first?.extra?.systemEvent, "group_announcement")
        XCTAssertEqual(parts.first?.extra?.action, "updated")
        XCTAssertEqual(parts.first?.extra?.actorID, "a-1")
        XCTAssertNil(parts.first?.extra?.pollID)
    }

    // MARK: 本地化

    func testLocalizesToEveryLanguageKeepingName() throws {
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(
            try systemMessage("Ana María 张 actualizó el anuncio del grupo", extraJSON: updatedExtra)))
        let expected: [AppLanguage: String] = [
            .spanish: "Ana María 张 actualizó el anuncio del grupo",
            .english: "Ana María 张 updated the group announcement",
            .simplifiedChinese: "Ana María 张 更新了群公告",
        ]
        for (language, text) in expected {
            XCTAssertEqual(notice.localizedText(language: language), text, "\(language)")
        }
        var seen = Set<String>()
        for language in AppLanguage.allCases {
            let text = notice.localizedText(language: language)
            XCTAssertTrue(text.contains("Ana María 张"), "\(language)")
            XCTAssertFalse(text.contains("%@"), "\(language)")
            seen.insert(text)
        }
        XCTAssertEqual(seen.count, AppLanguage.allCases.count, "每种语言应有独立译文")
        for language in AppLanguage.allCases {
            let view = RedCodeL10n.string("chat_system_group_announcement_view", language: language)
            XCTAssertNotEqual(view, "chat_system_group_announcement_view", "\(language)")
        }
        XCTAssertEqual(RedCodeL10n.string("chat_system_group_announcement_view", language: .spanish), "Ver")
    }

    func testDeletedLocalizationAndNamesWithFormatCharacters() throws {
        let notice = try XCTUnwrap(GroupAnnouncementSystemNotice.parse(
            try systemMessage("a%@b [x] eliminó el anuncio del grupo", extraJSON: nil)))
        XCTAssertEqual(notice.localizedText(language: .english), "a%@b [x] deleted the group announcement")
        XCTAssertEqual(notice.localizedText(language: .simplifiedChinese), "a%@b [x] 删除了群公告")
    }

    func testChatListPreviewIsLocalized() {
        XCTAssertEqual(
            RedCodeUserText.localizedGroupAnnouncementNotice("Ana actualizó el anuncio del grupo", language: .english),
            "Ana updated the group announcement"
        )
        XCTAssertEqual(
            RedCodeUserText.localizedGroupAnnouncementNotice("Ana eliminó el anuncio del grupo", language: .german),
            "Ana hat die Gruppenankündigung gelöscht"
        )
        XCTAssertNil(RedCodeUserText.localizedGroupAnnouncementNotice("Hola mundo"))
        // 默认界面语言（西语）下摘要与原文一致，且不影响普通文本。
        XCTAssertEqual(RedCodeUserText.localizedSummary("Ana actualizó el anuncio del grupo"),
                       GroupAnnouncementSystemNotice.parse(text: "Ana actualizó el anuncio del grupo", extra: nil)?.localizedText())
        XCTAssertEqual(RedCodeUserText.localizedSummary("Hola mundo"), "Hola mundo")
    }
}
