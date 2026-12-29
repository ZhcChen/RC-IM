import SwiftUI
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 011 T032 D1 的 iOS 核对：Android 上传中文件气泡在“按内容定宽”（intrinsic 测量）下因进度条的 SubcomposeLayout 崩溃。
/// iOS 的进度条是 `GeometryReader`，SwiftUI 没有 intrinsic 限制；这里把上传中各状态的文件气泡放进真实 `MessageBubble`，
/// 既按聊天页宽度布局，也用 `.fixedSize()` 走理想尺寸（与按内容定宽对应），确认都能渲染、宽度稳定（不随进度跳变）。
@MainActor
final class V4UploadingFileBubbleRenderTests: XCTestCase {
    private enum State: String, CaseIterable {
        case noProgress, queued, uploadingZero, uploadingHalf, finished, failed
    }

    private func progress(for state: State) -> MessageUploadProgress? {
        let progress = MessageUploadProgress()
        switch state {
        case .noProgress, .failed: return nil
        case .queued: return progress
        case .uploadingZero:
            progress.begin(fileCount: 1)
        case .uploadingHalf:
            progress.begin(fileCount: 1)
            progress.update(fileIndex: 0, fileCount: 1, progress: UploadProgress(sent: 30_000_000, total: 60_000_000))
        case .finished:
            progress.begin(fileCount: 1)
            progress.finish()
        }
        return progress
    }

    private func bubble(_ state: State) -> MessageBubble {
        let message = ChatMessage(
            id: "local-\(state.rawValue)", roomID: "r", senderID: "me", senderName: "Yo", content: "[文件]",
            messageType: .file, status: state == .failed ? .failed : .sending, timestamp: Date(timeIntervalSince1970: 1_000),
            parts: [ChatMessagePart(
                position: 0, partType: .file,
                attachment: ChatMessageAttachment(key: "file:///tmp/doc_d1_grande.zip", name: "doc_d1_grande.zip",
                                                  mimeType: "application/zip", size: 60_000_170)
            )],
            attachments: [ChatMessageAttachment(key: "file:///tmp/doc_d1_grande.zip", name: "doc_d1_grande.zip",
                                                mimeType: "application/zip", size: 60_000_170)]
        )
        var bubble = MessageBubble(
            message: message, isSelf: true, roomID: "r", token: nil, mediaAPI: nil, attachmentCache: nil, pollController: nil,
            resolveAttachment: nil, resolveThumbnail: nil, onReactionTap: nil, currentUserID: "me"
        )
        bubble.uploadProgress = progress(for: state)
        return bubble
    }

    private func render<V: View>(_ view: V) -> CGImage? {
        let renderer = ImageRenderer(content: view
            .v4Theme(V4Theme(isDark: false))
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.v4ChatContentWidth, 390))
        renderer.scale = 1
        return renderer.cgImage
    }

    func testUploadingFileBubbleRendersInTimelineWidthAndIdealSize() throws {
        var idealWidths: [State: Int] = [:]
        for state in State.allCases {
            let timeline = try XCTUnwrap(render(bubble(state).frame(width: 390)), "\(state) 按聊天页宽度渲染失败")
            XCTAssertEqual(timeline.width, 390)
            XCTAssertGreaterThan(timeline.height, 40, "\(state) 气泡有内容")
            let ideal = try XCTUnwrap(render(bubble(state).fixedSize()), "\(state) 理想尺寸渲染失败")
            XCTAssertGreaterThan(ideal.width, 190, "\(state) 文件卡片至少 190pt")
            XCTAssertLessThanOrEqual(ideal.width, 390, "\(state) 理想宽度不应被进度条撑到无穷")
            idealWidths[state] = ideal.width
        }
        // 进度从等待到 50% 气泡宽度不变（进度条只按已有宽度填充，不参与定宽）。
        XCTAssertEqual(idealWidths[.queued], idealWidths[.uploadingZero])
        XCTAssertEqual(idealWidths[.uploadingZero], idealWidths[.uploadingHalf])
    }
}
