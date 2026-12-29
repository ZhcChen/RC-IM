import Foundation
import XCTest
@testable import RedCodeNetworking

/// 024 @ 提及：消息与会话摘要的新增字段解码（缺省、类型不对都按“无 @”处理，旧服务端兼容）。
final class MentionModelDecodingTests: XCTestCase {
    private func message(_ extra: String) throws -> ChatMessage {
        let json = """
        {"id":"m1","room_id":"r1","sender_id":"u2","content":"hi","created_at":"2026-12-17T10:00:00Z"\(extra)}
        """
        return try JSONDecoder().decode(ChatMessage.self, from: Data(json.utf8))
    }

    private func summary(_ extra: String) throws -> ChatSummary {
        let json = """
        {"room_id":"r1","room_type":"group","name":"G","unread_count":3\(extra)}
        """
        return try JSONDecoder().decode(ChatSummary.self, from: Data(json.utf8))
    }

    func testMessageDecodesMentionFields() throws {
        let decoded = try message(#","mentioned_user_ids":["u1","u3"],"mention_all":true"#)
        XCTAssertEqual(decoded.mentionedUserIDs, ["u1", "u3"])
        XCTAssertTrue(decoded.mentionAll)
    }

    func testMessageMentionFieldsDefaultWhenMissingOrMalformed() throws {
        let missing = try message("")
        XCTAssertEqual(missing.mentionedUserIDs, [])
        XCTAssertFalse(missing.mentionAll)

        let nulls = try message(#","mentioned_user_ids":null,"mention_all":null"#)
        XCTAssertEqual(nulls.mentionedUserIDs, [])
        XCTAssertFalse(nulls.mentionAll)

        let wrongTypes = try message(#","mentioned_user_ids":"u1","mention_all":"yes""#)
        XCTAssertEqual(wrongTypes.mentionedUserIDs, [])
        XCTAssertFalse(wrongTypes.mentionAll)

        let mixed = try message(#","mentioned_user_ids":["u1",7,null,"","u2"]"#)
        XCTAssertEqual(mixed.mentionedUserIDs, ["u1", "u2"], "数组里的坏元素丢弃，不让整条消息解码失败")
    }

    func testMentionsUserRule() throws {
        let named = try message(#","mentioned_user_ids":["u1"]"#)
        XCTAssertTrue(named.mentions(userID: "u1"))
        XCTAssertFalse(named.mentions(userID: "u9"))
        XCTAssertFalse(named.mentions(userID: nil))

        let all = try message(#","mention_all":true"#)
        XCTAssertTrue(all.mentions(userID: "anyone"))
        XCTAssertFalse(all.mentions(userID: "u2"), "发送者本人不算")

        let selfMention = try message(#","mentioned_user_ids":["u2"]"#)
        XCTAssertFalse(selfMention.mentions(userID: "u2"))

        let deleted = try message(#","mentioned_user_ids":["u1"],"is_deleted":true"#)
        XCTAssertFalse(deleted.mentions(userID: "u1"), "已撤回 / 删除的不算")

        let system = try message(#","mentioned_user_ids":["u1"],"message_type":"system""#)
        XCTAssertFalse(system.mentions(userID: "u1"))
    }

    func testMentionFieldsSurviveMetaCacheRoundTripAndLegacyCache() throws {
        let meta = ChatMessageMeta(mentionedUserIDs: ["u1"], mentionAll: true)
        let data = try JSONEncoder().encode(meta)
        let restored = try JSONDecoder().decode(ChatMessageMeta.self, from: data)
        XCTAssertEqual(restored, meta)

        // 旧缓存的 meta JSON 没有这两个键。
        let legacy = try JSONDecoder().decode(ChatMessageMeta.self, from: Data(#"{"sender_account_deleted":true}"#.utf8))
        XCTAssertEqual(legacy.mentionedUserIDs, [])
        XCTAssertFalse(legacy.mentionAll)
        XCTAssertTrue(legacy.senderAccountDeleted)
        // 没有 @ 时不写这两个键（旧缓存形状不变）。
        let plain = String(data: try JSONEncoder().encode(ChatMessageMeta()), encoding: .utf8) ?? ""
        XCTAssertFalse(plain.contains("mention"))
    }

    func testChatSummaryDecodesMentionFields() throws {
        let decoded = try summary(#","unread_mention_count":2,"first_unread_mention_message_id":"m7""#)
        XCTAssertEqual(decoded.unreadMentionCount, 2)
        XCTAssertEqual(decoded.firstUnreadMentionMessageID, "m7")
    }

    func testChatSummaryMentionFieldsDefaultWhenMissingOrMalformed() throws {
        let missing = try summary("")
        XCTAssertEqual(missing.unreadMentionCount, 0)
        XCTAssertNil(missing.firstUnreadMentionMessageID)

        let nulls = try summary(#","unread_mention_count":null,"first_unread_mention_message_id":null"#)
        XCTAssertEqual(nulls.unreadMentionCount, 0)
        XCTAssertNil(nulls.firstUnreadMentionMessageID)

        let bad = try summary(#","unread_mention_count":-4,"first_unread_mention_message_id":"  ""#)
        XCTAssertEqual(bad.unreadMentionCount, 0)
        XCTAssertNil(bad.firstUnreadMentionMessageID)
    }

    func testUpdatingKeepsMentionFieldsAndClampsToUnread() throws {
        var chat = try summary(#","unread_mention_count":2,"first_unread_mention_message_id":"m7""#)
        chat = chat.updating(displayName: "Renamed")
        XCTAssertEqual(chat.unreadMentionCount, 2, "其它改写不丢 @ 字段")
        XCTAssertEqual(chat.firstUnreadMentionMessageID, "m7")

        let lowered = chat.updating(unreadCount: 1)
        XCTAssertEqual(lowered.unreadMentionCount, 1, "@ 数不超过未读数")

        let cleared = chat.updating(unreadCount: 0)
        XCTAssertEqual(cleared.unreadMentionCount, 0)
        XCTAssertNil(cleared.firstUnreadMentionMessageID, "已读清零时一并清掉最早一条")
    }
}
