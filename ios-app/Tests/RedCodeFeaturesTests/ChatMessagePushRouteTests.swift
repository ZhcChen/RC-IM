import XCTest
import RedCodeNetworking
@testable import RedCodeFeatures

/// D1：转发 / 已读详情页推入后聊天页 `onDisappear` 会 `leaveRoom()` 清空消息；
/// 目的地必须只用推入时的快照，不能再回查聊天页消息列表（v3 2.5.0 修复，v4 的转发 / 已读页同样适用）。
final class ChatMessagePushRouteTests: XCTestCase {
    func testRouteSnapshotsFieldsNeededByForwardAndReadsPages() {
        let message = ChatMessage(id: "m1", roomID: "r1", senderID: "s1", senderName: "Ana",
                                  content: "Hola equipo", timestamp: Date())
        let route = ChatMessagePushRoute(message: message)
        XCTAssertEqual(route.id, "m1")
        XCTAssertEqual(route.messageID, "m1")
        XCTAssertEqual(route.senderID, "s1")
        XCTAssertEqual(route.previewText, message.translatableText)
        XCTAssertEqual(route.previewText, "Hola equipo")
    }

    func testRouteIsValueTypeIndependentOfLaterMessageChanges() {
        var messages = [ChatMessage(id: "m1", roomID: "r1", senderID: "s1", senderName: "Ana",
                                    content: "Hola", timestamp: Date())]
        let route = ChatMessagePushRoute(message: messages[0])
        messages.removeAll() // 等价于 leaveRoom() 清空消息
        XCTAssertTrue(messages.isEmpty)
        XCTAssertEqual(route, ChatMessagePushRoute(messageID: "m1", senderID: "s1", previewText: "Hola"))
    }

    func testReadsRouteKeepsMessageSnapshotForV4PreviewBubble() {
        let message = ChatMessage(id: "m1", roomID: "r1", senderID: "s1", senderName: "Ana",
                                  content: "Hola", timestamp: Date())
        let route = ChatMessagePushRoute(message: message)
        XCTAssertEqual(route.message, message)
        // 相等只看 ID / 发送者 / 预览，消息快照不参与。
        XCTAssertEqual(route, ChatMessagePushRoute(messageID: "m1", senderID: "s1", previewText: "Hola"))
        XCTAssertNil(ChatMessagePushRoute(messageID: "m1", senderID: "s1", previewText: "Hola").message)
    }

    func testForwardRouteSnapshotsIDsAndFirstPreviewInOrder() {
        let first = ChatMessage(id: "m1", roomID: "r1", senderID: "s1", senderName: "Ana",
                                content: "Primero", timestamp: Date())
        let second = ChatMessage(id: "m2", roomID: "r1", senderID: "s2", senderName: "Luis",
                                 content: "Segundo", timestamp: Date())
        var messages = [first, second]
        let route = ChatForwardRoute(messages: messages)
        messages.removeAll() // 等价于 leaveRoom() 清空消息
        XCTAssertEqual(route.messageIDs, ["m1", "m2"])
        XCTAssertEqual(route.previewText, first.translatableText)
        XCTAssertEqual(route.id, "m1,m2")
        XCTAssertEqual(ChatForwardRoute(messages: []).previewText, "")
    }
}
