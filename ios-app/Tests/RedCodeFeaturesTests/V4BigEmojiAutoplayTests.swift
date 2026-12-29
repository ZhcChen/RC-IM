import XCTest
@testable import RedCodeFeatures

/// 大表情只在消息刚到时自动播放；进入会话看到的历史消息不重播。
@MainActor
final class V4BigEmojiAutoplayTests: XCTestCase {
    func testOnlyFreshMessagesAutoplay() {
        let now = Date(timeIntervalSince1970: 1_800_000_000)
        XCTAssertTrue(V4BigEmojiMessageGlyphs.isFresh(sentAt: now.addingTimeInterval(-2), now: now))
        // 本机时钟比服务端慢一点时，刚到的消息时间戳在“未来”。
        XCTAssertTrue(V4BigEmojiMessageGlyphs.isFresh(sentAt: now.addingTimeInterval(3), now: now))
        XCTAssertFalse(V4BigEmojiMessageGlyphs.isFresh(sentAt: now.addingTimeInterval(-60), now: now))
        XCTAssertFalse(V4BigEmojiMessageGlyphs.isFresh(sentAt: now.addingTimeInterval(-86_400), now: now))
        XCTAssertFalse(V4BigEmojiMessageGlyphs.isFresh(sentAt: nil, now: now))
    }
}
