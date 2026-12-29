import Foundation
import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

// MARK: - 正文可点击片段识别（逐条比对 config/client/text-entities.json）

final class TextEntitiesSpecTests: XCTestCase {
    private struct Spec: Decodable {
        struct Case: Decodable {
            let text: String
            let expect: [[String]]
        }
        let version: Int
        let cases: [Case]
    }

    /// 直接读仓库根的规则文件（三端唯一来源），不复制测试资源，避免两份漂移。
    private static var specURL: URL {
        URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent() // RedCodeFeaturesTests
            .deletingLastPathComponent() // Tests
            .deletingLastPathComponent() // ios-app
            .deletingLastPathComponent() // 仓库根
            .appendingPathComponent("config/client/text-entities.json")
    }

    func testEverySpecCaseMatches() throws {
        let data = try Data(contentsOf: Self.specURL)
        let spec = try JSONDecoder().decode(Spec.self, from: data)
        XCTAssertEqual(spec.version, 1, "规则版本变化时同步检查 iOS 识别器")
        XCTAssertGreaterThanOrEqual(spec.cases.count, 19)
        for item in spec.cases {
            let got = TextEntities.find(in: item.text).map { [$0.kind.rawValue, $0.text] }
            XCTAssertEqual(got, item.expect, "text: \(item.text)")
        }
    }

    func testRangesPointAtOriginalText() {
        let text = "链接：https://example.com/x，电话5512345678"
        let entities = TextEntities.find(in: text)
        XCTAssertEqual(entities.map(\.kind), [.url, .phone])
        for entity in entities {
            XCTAssertEqual((text as NSString).substring(with: entity.range), entity.text)
        }
    }

    func testURLNormalizationAndSchemeGate() throws {
        let www = try XCTUnwrap(TextEntities.find(in: "ve a www.67mall.com").first)
        XCTAssertEqual(www.webURL?.absoluteString, "https://www.67mall.com")
        XCTAssertEqual(www.linkURL, www.webURL)
        XCTAssertTrue(TextEntities.find(in: "abcwww.example.com").isEmpty, "前一个字符是字母时不识别")
        XCTAssertTrue(TextEntities.find(in: "javascript:alert(1)").isEmpty)
    }

    func testCustomLinkRoundTripForNonURLKinds() throws {
        for (text, kind) in [("b@c.mx", TextEntity.Kind.email), ("+52 55 1234 5678", .phone), ("4111 1111 1111 1111", .card)] {
            let entity = try XCTUnwrap(TextEntities.find(in: text).first, text)
            XCTAssertEqual(entity.kind, kind)
            let link = try XCTUnwrap(entity.linkURL)
            XCTAssertEqual(link.scheme, TextEntityLink.scheme)
            let parsed = try XCTUnwrap(TextEntityLink.parse(link))
            XCTAssertEqual(parsed.kind, kind)
            XCTAssertEqual(parsed.value, text)
        }
        XCTAssertNil(TextEntityLink.parse(URL(string: "https://a.com")!))
        XCTAssertNil(TextEntityLink.parse(URL(string: "redcode-entity://url?v=x")!), "url 不走自定义 scheme")
        XCTAssertEqual(TextEntityLink.dialable("+52 1 55-1234 5678"), "+5215512345678")
    }

    func testSegmentsKeepTextAndCombineWithMentionAll() {
        let text = "@all mira https://a.com ya"
        let segments = MessageBodySegmenter.segments(
            text: text,
            entities: TextEntities.find(in: text),
            mentionRanges: MentionAll.ranges(in: text)
        )
        XCTAssertEqual(segments.map(\.text).joined(), text)
        XCTAssertEqual(segments.first?.isMention, true)
        XCTAssertEqual(segments.first { $0.link != nil }?.text, "https://a.com")
        XCTAssertEqual(segments.first { $0.link != nil }?.link?.absoluteString, "https://a.com")
        XCTAssertTrue(MessageBodySegmenter.segments(text: "", entities: [], mentionRanges: []).isEmpty)
    }

    func testAttributedStringCarriesLinks() {
        let text = "correo b@c.mx"
        let segments = MessageBodySegmenter.segments(text: text, entities: TextEntities.find(in: text), mentionRanges: [])
        let attributed = MessageBodySegmenter.attributed(segments, mentionFont: .body, mentionColor: .red, linkColor: .blue)
        XCTAssertEqual(String(attributed.characters), text)
        let links = attributed.runs.compactMap(\.link)
        XCTAssertEqual(links.count, 1)
        XCTAssertEqual(TextEntityLink.parse(links[0])?.value, "b@c.mx")
    }
}

// MARK: - 消息菜单：已读详情条件与顺序

@MainActor
final class MessageSheetReadsRuleTests: XCTestCase {
    private func ids(
        sender: String = "me", id: String = "m1", status: ChatMessageStatus? = .sent, isGroup: Bool = true
    ) -> [String] {
        let message = ChatMessage(
            id: id, roomID: "r", senderID: sender, senderName: sender, content: "hola", status: status,
            timestamp: Date(timeIntervalSince1970: 1)
        )
        return MessageSheetActionBuilder.actionIDs(.init(
            message: message, currentUserID: "me", isGroup: isGroup, isFavorited: false, canEdit: false,
            canForward: true, canFavorite: true, canTranslate: true, canCopy: true
        ))
    }

    func testReadsOnlyForOwnSentGroupMessages() {
        XCTAssertTrue(ids().contains("reads"))
        XCTAssertTrue(ids(status: .read).contains("reads"))
        XCTAssertTrue(ids(status: nil).contains("reads"), "服务端历史消息无本地状态")
        XCTAssertFalse(ids(sender: "other").contains("reads"), "他人消息不显示")
        XCTAssertFalse(ids(isGroup: false).contains("reads"), "私聊不显示")
        XCTAssertFalse(ids(id: "local-1", status: .sending).contains("reads"), "未发送成功不显示")
        XCTAssertFalse(ids(id: "local-1", status: .failed).contains("reads"))
        XCTAssertFalse(ids(status: .failed).contains("reads"))
    }

    func testCopyIsSecondAfterQuoteAndOrderIsUnified() {
        XCTAssertEqual(ids(), ["quote", "copy", "forward", "favorite", "translate", "reads", "pin", "delete"])
        XCTAssertEqual(ids(sender: "other"), ["quote", "copy", "forward", "favorite", "translate", "pin"])
    }
}

// MARK: - 创建投票默认单选

final class PollAnswerModeTests: XCTestCase {
    func testDefaultIsSingleChoiceAndMapsToMultipleFlag() {
        XCTAssertEqual(PollAnswerMode.defaultMode, .single)
        XCTAssertFalse(PollAnswerMode.defaultMode.isMultiple)
        XCTAssertTrue(PollAnswerMode.multiple.isMultiple)
        XCTAssertEqual(PollAnswerMode.allCases, [.single, .multiple])
    }

    func testLabelsAndHintsExistInSpanishChineseEnglish() {
        let expected: [AppLanguage: [String: String]] = [
            .spanish: [
                "poll_mode_single": "Opción única", "poll_mode_multiple": "Opción múltiple",
                "poll_mode_single_hint": "Los participantes podrán elegir una sola opción.",
            ],
            .simplifiedChinese: [
                "poll_mode_single": "单选", "poll_mode_multiple": "多选", "poll_mode_single_hint": "参与者只能选择一项。",
            ],
            .english: ["poll_mode_single": "Single choice", "poll_mode_multiple": "Multiple choice"],
        ]
        for (language, pairs) in expected {
            for (key, value) in pairs {
                XCTAssertEqual(RedCodeL10n.string(key, language: language), value, "\(language) \(key)")
            }
        }
        for language in AppLanguage.allCases {
            for mode in PollAnswerMode.allCases {
                XCTAssertNotEqual(RedCodeL10n.string(mode.titleKey, language: language), mode.titleKey, "\(language)")
                XCTAssertNotEqual(RedCodeL10n.string(mode.hintKey, language: language), mode.hintKey, "\(language)")
            }
            for key in ["poll_mode_title", "chat_entity_copy_link", "chat_entity_send_email", "chat_entity_call"] {
                XCTAssertNotEqual(RedCodeL10n.string(key, language: language), key, "\(language) \(key)")
            }
        }
    }
}
