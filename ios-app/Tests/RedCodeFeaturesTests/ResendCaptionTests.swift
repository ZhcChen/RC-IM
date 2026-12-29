import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 重发附件消息：本地回显用“[图片]”这类占位摘要充当 content，它不是用户输入，
/// 不能当说明文字发出（否则服务端补文字部件，收件人在图片下看到中文“[图片]”）。
final class ResendCaptionTests: XCTestCase {
    private func message(content: String) -> ChatMessage {
        ChatMessage(id: "local-1", roomID: "r1", senderID: "u1", senderName: "Me", content: content,
                    timestamp: Date(timeIntervalSince1970: 1))
    }

    func testPlaceholderSummaryIsNotResentAsCaption() {
        for placeholder in ["[图片]", "[图片] [图片]", "[视频]", "[语音]", "[文件]", " [图片] "] {
            XCTAssertNil(message(content: placeholder).resendCaption, placeholder)
        }
    }

    func testEmptyContentHasNoCaption() {
        XCTAssertNil(message(content: "").resendCaption)
        XCTAssertNil(message(content: "  \n").resendCaption)
    }

    func testRealCaptionIsKeptTrimmed() {
        XCTAssertEqual(message(content: " mira esto ").resendCaption, "mira esto")
        XCTAssertEqual(message(content: "mira [图片] esto").resendCaption, "mira [图片] esto")
    }
}
