import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// T022（FR-050/FR-051）：不支持内容的统一占位与本地原始数据保存。
@MainActor
final class UnsupportedContentPresentationTests: XCTestCase {
    private var placeholder: String { RedCodeL10n.string("chat_unsupported_message") }

    private func decode(_ json: String) throws -> ChatMessage {
        try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
    }

    private func message(
        content: String = "",
        type: ChatMessageType = .text,
        parts: [ChatMessagePart] = []
    ) -> ChatMessage {
        ChatMessage(
            id: "m1", roomID: "r1", senderID: "u2", senderName: "Alice", content: content,
            messageType: type, timestamp: Date(timeIntervalSince1970: 1), parts: parts
        )
    }

    // MARK: - 文案

    func testUnsupportedKeysExistInEveryLanguage() {
        for language in AppLanguage.allCases {
            for key in ["chat_unsupported_message", "chat_unsupported_conversation"] {
                let value = RedCodeL10n.string(key, language: language)
                XCTAssertNotEqual(value, key, "\(language) 缺少 \(key)")
                XCTAssertFalse(value.isEmpty)
            }
        }
        XCTAssertEqual(RedCodeL10n.string("chat_unsupported_message", language: .spanish), "Mensaje no compatible con esta versión")
        XCTAssertEqual(RedCodeL10n.string("chat_unsupported_message", language: .simplifiedChinese), "当前版本不支持此消息")
        XCTAssertFalse(RedCodeUserText.containsCJK(RedCodeL10n.string("chat_unsupported_conversation", language: .spanish)))
    }

    func testServerTokensAreLocalized() {
        XCTAssertEqual(RedCodeUserText.localizedSummary(ChatSummary.unsupportedMessageToken), "[\(placeholder)]")
        XCTAssertEqual(
            RedCodeUserText.localizedConversationName(ChatSummary.unsupportedConversationName),
            RedCodeL10n.string("chat_unsupported_conversation")
        )
    }

    // MARK: - 占位规则

    func testUnknownTypeWithContentShowsContent() {
        let msg = message(content: "hola", type: .unknown("sticker"))
        XCTAssertNil(msg.unsupportedPlaceholderIfNeeded)
        XCTAssertEqual(msg.previewText, "hola")
        XCTAssertEqual(PushController.previewText(for: msg), "hola")
    }

    func testUnknownTypeWithoutContentShowsPlaceholderEverywhere() {
        let msg = message(type: .unknown("sticker"))
        XCTAssertEqual(msg.unsupportedPlaceholderIfNeeded, placeholder)
        XCTAssertEqual(msg.previewText, "[\(placeholder)]")
        XCTAssertEqual(PushController.previewText(for: msg), "[\(placeholder)]")
        XCTAssertEqual(ChatPinnedPresentation.fullText(msg), "[\(placeholder)]")
    }

    func testUnknownPartOnlyMessageShowsPlaceholderNotBlank() throws {
        let msg = try decode("""
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"image",
         "parts":[{"position":0,"part_type":"sticker","attachment":{"key":"k"}}]}
        """)
        XCTAssertTrue(msg.attachments.isEmpty, "未知分片的附件不交给附件区渲染")
        XCTAssertEqual(msg.unsupportedPlaceholderIfNeeded, placeholder)
    }

    func testKnownAttachmentAlongsideUnknownPartKeepsAttachmentWithoutPlaceholder() throws {
        let msg = try decode("""
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"mixed",
         "parts":[{"position":0,"part_type":"image","attachment":{"key":"k-img"}},{"position":1,"part_type":"sticker"}]}
        """)
        XCTAssertEqual(msg.attachments.map(\.key), ["k-img"])
        XCTAssertNil(msg.unsupportedPlaceholderIfNeeded)
    }

    func testKnownMessagesAreUnaffected() {
        XCTAssertNil(message(content: "", type: .text).unsupportedPlaceholderIfNeeded)
        XCTAssertNil(message(content: "", type: .image).unsupportedPlaceholderIfNeeded)
        XCTAssertEqual(message(content: "", type: .image).previewText, RedCodeL10n.string("chat_preview_image"))
    }

    func testQuotePreviewUsesPlaceholderForUnknownType() {
        let unknown = ChatMessageQuote(id: "q", roomID: "r1", senderID: "u2", senderName: "A", content: "", messageType: .unknown("sticker"))
        XCTAssertEqual(unknown.previewText, placeholder)
        let unknownPart = ChatMessageQuote(
            id: "q", roomID: "r1", senderID: "u2", senderName: "A", content: "",
            parts: [ChatMessagePart(position: 0, partType: .unknown(""))]
        )
        XCTAssertEqual(unknownPart.previewText, placeholder)
        let text = ChatMessageQuote(id: "q", roomID: "r1", senderID: "u2", senderName: "A", content: "[图片]", messageType: .unknown("x"))
        XCTAssertEqual(text.previewText, "[\(RedCodeL10n.string("chat_type_image"))]")
        let legacy = ChatMessageQuote(id: "q", roomID: "r1", senderID: "u2", senderName: "A", content: "")
        XCTAssertEqual(legacy.previewText, "[\(RedCodeL10n.string("chat_type_message"))]")
    }

    func testQuotePreviewDropsAttachmentPlaceholderWhenCaptionExists() {
        let image = RedCodeL10n.string("chat_type_image")
        let withParts = ChatMessageQuote(
            id: "q", roomID: "r1", senderID: "u2", senderName: "A",
            content: "I need to send a box like this [图片]", messageType: .image,
            parts: [
                ChatMessagePart(position: 0, partType: .text, text: "I need to send a box like this"),
                ChatMessagePart(position: 1, partType: .image),
            ]
        )
        XCTAssertEqual(withParts.previewText, "I need to send a box like this")
        let legacy = ChatMessageQuote(
            id: "q", roomID: "r1", senderID: "u2", senderName: "A",
            content: "caja [图片] [视频] [文件]", messageType: .image
        )
        XCTAssertEqual(legacy.previewText, "caja")
        let onlyImage = ChatMessageQuote(
            id: "q", roomID: "r1", senderID: "u2", senderName: "A",
            content: "[图片]", messageType: .image, timestamp: Date(timeIntervalSince1970: 1),
            parts: [ChatMessagePart(position: 0, partType: .image)]
        )
        XCTAssertEqual(onlyImage.previewText, "[\(image)]")
        let twoImages = ChatMessageQuote(
            id: "q", roomID: "r1", senderID: "u2", senderName: "A", content: "[图片] [图片]", messageType: .image
        )
        XCTAssertEqual(twoImages.previewText, "[\(image)] [\(image)]")
    }

    func testComposerReplyPreviewDropsAttachmentPlaceholderWhenCaptionExists() {
        let image = RedCodeL10n.string("chat_type_image")
        let captioned = ChatMessage(
            id: "m1", roomID: "r1", senderID: "u2", senderName: "A",
            content: "QA quote [图片]", messageType: .mixed, timestamp: Date(timeIntervalSince1970: 1),
            parts: [
                ChatMessagePart(position: 0, partType: .text, text: "QA quote"),
                ChatMessagePart(position: 1, partType: .image),
            ]
        )
        XCTAssertEqual(captioned.replyPreviewText, "QA quote")
        let onlyImage = ChatMessage(
            id: "m2", roomID: "r1", senderID: "u2", senderName: "A",
            content: "[图片]", messageType: .image, timestamp: Date(timeIntervalSince1970: 1),
            parts: [ChatMessagePart(position: 0, partType: .image)]
        )
        XCTAssertEqual(onlyImage.replyPreviewText, "[\(image)]")
    }

    func testSearchResultDisplayTextForUnknownType() {
        func result(content: String, type: String, matched: String? = nil) -> MessageSearchDisplayResult {
            MessageSearchDisplayResult(
                id: "s1", roomID: "r1", roomName: "g", senderName: "A", content: content,
                messageType: type, timestamp: Date(), matchedText: matched, source: "remote"
            )
        }
        XCTAssertEqual(result(content: "", type: "sticker").displayText, placeholder)
        XCTAssertEqual(result(content: "hola", type: "sticker").displayText, "hola")
        XCTAssertEqual(result(content: "hola", type: "sticker", matched: "ho").displayText, "ho")
        XCTAssertEqual(result(content: "", type: "text").displayText, "")
    }

    func testUnknownConversationTypeIsNotTreatedAsPrivate() {
        XCTAssertFalse(ChatClearHistoryPolicy.isAllowed(
            roomType: .unknown("channel"),
            runtime: nil,
            currentUserID: "u1",
            ownerID: "u1"
        ))
        XCTAssertNotEqual(ChatType(rawValue: "channel"), .privateChat)
    }

    // MARK: - 本地缓存保存原始数据

    func testCacheDraftStoresRawServerPayloadAndRawType() throws {
        let msg = try decode("""
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"Sticker",
         "parts":[{"position":0,"part_type":"sticker","extra":{"sticker":{"pack_id":"p","item_id":"i"}}}],
         "future":{"k":"v"}}
        """)
        let draft = msg.cacheDraft
        XCTAssertEqual(draft.messageType, "Sticker")
        let payload = try XCTUnwrap(draft.serverPayloadJSON)
        XCTAssertTrue(payload.contains(#""future":{"k":"v"}"#))
        XCTAssertTrue(payload.contains(#""item_id":"i""#))

        let restored = ChatMessage(cacheDraft: draft)
        XCTAssertEqual(restored.messageType, .unknown("Sticker"))
        XCTAssertEqual(restored.parts.first?.partType, .unknown("sticker"))
        XCTAssertNotNil(restored.rawPayload)
        XCTAssertEqual(restored.unsupportedPlaceholderIfNeeded, placeholder)
    }

    func testCopiesKeepRawPayloadThroughLocalUpdates() throws {
        let msg = try decode(#"{"id":"m1","room_id":"r1","sender_id":"u2","content":"x","message_type":"sticker"}"#)
        let updated = msg.replacingStatus(.read).replacingPinned(true).replacingReactions([])
        XCTAssertEqual(updated.cacheDraft.serverPayloadJSON, msg.cacheDraft.serverPayloadJSON)
        XCTAssertNotNil(updated.cacheDraft.serverPayloadJSON)
    }

    func testRestoreRerendersUnsupportedCachedTypeFromServerPayload() throws {
        // 模拟旧版本缓存：当时不认识该类型（存为原始串，分片为不支持），而原始 JSON 里是当前版本认识的结构。
        let draft = RedCodeMessageDraft(
            id: "m1", roomID: "r1", senderID: "u2", senderName: "Alice", content: "",
            messageType: "legacy_unknown", timestamp: Date(timeIntervalSince1970: 1),
            rawPayloadJSON: #"{"parts":[{"position":0,"part_type":"legacy_unknown"}],"reactions":[],"recalledByAdmin":false}"#,
            serverPayloadJSON: #"{"id":"m1","room_id":"r1","sender_id":"u2","content":"","message_type":"image","parts":[{"position":0,"part_type":"image","attachment":{"key":"k-img"}}]}"#
        )
        let restored = ChatMessage(cacheDraft: draft)
        XCTAssertEqual(restored.messageType, .image)
        XCTAssertEqual(restored.attachments.map(\.key), ["k-img"])
        XCTAssertNil(restored.unsupportedPlaceholderIfNeeded)
    }

    func testRestoreWithoutServerPayloadStillShowsPlaceholder() {
        let draft = RedCodeMessageDraft(
            id: "m1", roomID: "r1", senderID: "u2", content: "", messageType: "sticker",
            timestamp: Date(timeIntervalSince1970: 1)
        )
        let restored = ChatMessage(cacheDraft: draft)
        XCTAssertEqual(restored.messageType, .unknown("sticker"))
        XCTAssertEqual(restored.unsupportedPlaceholderIfNeeded, placeholder)
    }

    func testCachedExtrasWithBrokenPartStillRestoreOtherParts() {
        let draft = RedCodeMessageDraft(
            id: "m1", roomID: "r1", senderID: "u2", content: "x", messageType: "text",
            timestamp: Date(timeIntervalSince1970: 1),
            rawPayloadJSON: #"{"parts":[{"position":0,"part_type":"text","text":"x"},7],"reactions":[{"reaction_key":"👍","count":1,"has_self":false},{}]}"#
        )
        let restored = ChatMessage(cacheDraft: draft)
        XCTAssertEqual(restored.parts.map(\.text), ["x"])
        XCTAssertEqual(restored.reactions.map(\.reactionKey), ["👍"])
    }
}
