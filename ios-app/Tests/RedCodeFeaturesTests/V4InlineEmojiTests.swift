import AppKit
import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 正文内联自绘表情（011 FR-013，T027 收尾）：切分规则 + 浅 / 深色正文混排快照。
///
/// `V4_CHAT_SNAPSHOT_DIR=<目录>` 时快照写到指定目录（`ios-chat-emoji-<变体>.png`，与聊天评审其它快照放在一起）。
@MainActor
final class V4InlineEmojiTests: XCTestCase {
    private var originalLoader: ((String) -> NSImage?)?

    override func setUp() async throws {
        RedCodeL10n.override = nil
        originalLoader = V4InlineEmojiImages.loader
        V4InlineEmojiImages.loader = Self.emojiFromRepository
        V4InlineEmojiImages.resetCache()
    }

    override func tearDown() async throws {
        if let originalLoader { V4InlineEmojiImages.loader = originalLoader }
        V4InlineEmojiImages.resetCache()
    }

    static func emojiFromRepository(_ name: String) -> NSImage? {
        NSImage(contentsOf: V4EmojiTests.repo
            .appendingPathComponent("ios-app/App/Assets.xcassets/V4Emoji/\(name).imageset/\(name)@3x.png"))
    }

    // MARK: - 切分

    func testSplitKeepsTextAndCustomEmojiInOrder() {
        let pieces = V4InlineEmoji.split("Hola 😂 ¿qué tal?👍")
        XCTAssertEqual(pieces, [
            .text("Hola "),
            .emoji(original: "😂", canonical: "😂"),
            .text(" ¿qué tal?"),
            .emoji(original: "👍", canonical: "👍"),
        ])
        // 拼回去与原文逐字相同（复制 / 发送仍为 Unicode）。
        XCTAssertEqual(pieces.map(\.source).joined(), "Hola 😂 ¿qué tal?👍")
    }

    func testVariationSelectorIsOptional() {
        // “❤”（不带 FE0F）与“❤️”都换成自绘的 ❤️，原文保留各自写法。
        XCTAssertEqual(V4InlineEmoji.split("❤"), [.emoji(original: "❤", canonical: "❤️")])
        XCTAssertEqual(V4InlineEmoji.split("❤️"), [.emoji(original: "❤️", canonical: "❤️")])
        XCTAssertEqual(V4InlineEmoji.split("✌️ok"), [.emoji(original: "✌️", canonical: "✌️"), .text("ok")])
    }

    func testTextPresentationSelectorStaysSystemText() {
        // FE0E 明确要求文本样式：不换图。
        XCTAssertEqual(V4InlineEmoji.split("❤\u{FE0E}"), [.text("❤\u{FE0E}")])
    }

    func testSkinToneModifierStaysSystemEmoji() {
        // 👍🏽 是一个字形簇，带肤色不在自绘集合内：整体保持系统字体，不拆成 👍 + 色块。
        XCTAssertEqual(V4InlineEmoji.split("ok👍🏽"), [.text("ok👍🏽")])
        XCTAssertFalse(V4InlineEmoji.containsCustomEmoji("👍🏽"))
    }

    func testZWJSequenceStaysSystemEmoji() {
        // 👨‍👩‍👧 由 👨 ZWJ 👩 ZWJ 👧 组成，整体不在集合内（即使组成部分是笑脸也不拆）；🤦‍♂️ 同理。
        XCTAssertEqual(V4InlineEmoji.split("👨‍👩‍👧"), [.text("👨‍👩‍👧")])
        XCTAssertEqual(V4InlineEmoji.split("🤦‍♂️😂"), [.text("🤦‍♂️"), .emoji(original: "😂", canonical: "😂")])
    }

    func testEmojiOutsideCatalogAndPlainTextStayText() {
        XCTAssertEqual(V4InlineEmoji.split("🦄 #1 ©"), [.text("🦄 #1 ©")])
        XCTAssertEqual(V4InlineEmoji.split("123"), [.text("123")])
        XCTAssertEqual(V4InlineEmoji.split(""), [])
        XCTAssertFalse(V4InlineEmoji.containsCustomEmoji("Hola 🦄 123"))
        XCTAssertTrue(V4InlineEmoji.containsCustomEmoji("Hola 😂"))
    }

    func testAdjacentCustomEmojiAreSeparatePieces() {
        XCTAssertEqual(V4InlineEmoji.split("😂😂🔥"), [
            .emoji(original: "😂", canonical: "😂"),
            .emoji(original: "😂", canonical: "😂"),
            .emoji(original: "🔥", canonical: "🔥"),
        ])
    }

    func testGlyphSizeScalesWithFont() {
        // 四档聊天字号 13/15/17/19：内联图边长随字号，底边落在基线上（不偏移）。
        XCTAssertEqual(V4FontScale.allCases.map { V4InlineEmoji.glyphSize(fontSize: $0.chatFontSize) }, [12, 14, 16, 18])
        XCTAssertEqual(V4InlineEmoji.baselineOffset(fontSize: 19), 0)
    }

    func testImageIsResizedPerPointSizeAndMissingAssetFallsBack() {
        XCTAssertNotNil(V4InlineEmojiImages.image(for: "😂", points: 18))
        V4InlineEmojiImages.loader = { _ in nil }
        V4InlineEmojiImages.resetCache()
        XCTAssertNil(V4InlineEmojiImages.image(for: "😂", points: 18))
    }

    /// 内联图不撑高行：三行正文（显式换行）每行夹一个表情，与同样三行纯文字相比高度差不超过 1.5pt（四档字号）。
    func testInlineEmojiKeepsLineHeight() throws {
        for scale in V4FontScale.allCases {
            let size = scale.chatFontSize
            func height(_ text: Text) -> CGFloat {
                let renderer = ImageRenderer(content: text.font(.system(size: size)).lineSpacing(3).fixedSize())
                renderer.scale = 1
                return renderer.cgImage.map { CGFloat($0.height) } ?? 0
            }
            let plain = height(Text(verbatim: "Hola\nqué tal\nhoy"))
            let mixed = height(V4InlineEmoji.text("Hola 😂\nqué 👍 tal\n🔥 hoy", fontSize: size))
            XCTAssertGreaterThan(plain, size * 3, "应为三行")
            XCTAssertLessThanOrEqual(abs(mixed - plain), 1.5, "字号 \(size)：纯文字 \(plain)，混排 \(mixed)")
        }
    }

    // MARK: - 快照

    func testRenderBodyEmojiSnapshots() throws {
        let directory = V4ChatSnapshotTests.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        for variant in V4ChatSnapshotTests.variants {
            let image = try XCTUnwrap(Self.cgImage(theme: variant.theme))
            XCTAssertEqual(CGFloat(image.width), V4InlineEmojiScene.size.width * V4ChatSnapshotTests.scale)
            let url = directory.appendingPathComponent("ios-chat-emoji-\(variant.name).png")
            let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
            CGImageDestinationAddImage(destination, image, nil)
            XCTAssertTrue(CGImageDestinationFinalize(destination))
        }
    }

    /// 有自绘图时与“资产缺失退回系统字体”渲染结果不同（证明正文确实换成了图）。
    func testBodyUsesCustomEmojiImages() throws {
        let theme = V4Theme(isDark: false)
        let drawn = try V4TestPixels(XCTUnwrap(Self.cgImage(theme: theme, scale: 1)))
        V4InlineEmojiImages.loader = { _ in nil }
        V4InlineEmojiImages.resetCache()
        let fallback = try V4TestPixels(XCTUnwrap(Self.cgImage(theme: theme, scale: 1)))
        XCTAssertGreaterThan(drawn.differingPixels(from: fallback, in: CGRect(x: 0, y: 0, width: 390, height: 600)), 300)
    }

    static func cgImage(theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4InlineEmojiScene()
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.v4ChatContentWidth, V4InlineEmojiScene.size.width)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

/// 正文混排场景：会话行预览、对方 / 己方文字气泡（含引用摘要）、不在集合内的 emoji 对照。
struct V4InlineEmojiScene: View {
    static let size = CGSize(width: 390, height: 640)

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            V4ChatRow(model: V4ChatRowModel(chat: Self.chat, context: V4ChatSnapshotData.rowContext)) {
                V4Avatar(name: "Ana López", colorIndex: 1)
            }
            .background(theme.colors.bg)
            VStack(spacing: 4) {
                ForEach(Self.messages, id: \.id) { message in
                    MessageBubble(
                        message: message,
                        isSelf: message.senderID == V4ChatSnapshotData.me,
                        roomID: "r",
                        token: nil,
                        mediaAPI: nil,
                        attachmentCache: nil,
                        pollController: nil,
                        resolveAttachment: nil,
                        resolveThumbnail: nil,
                        onReactionTap: nil,
                        currentUserID: V4ChatSnapshotData.me,
                        isGroup: false,
                        quoteSenderName: { _ in "Ana López" },
                        currentUserName: "Lucía Gómez"
                    )
                    .padding(.horizontal, V4BubbleMetrics.listPadding)
                }
            }
            .padding(.vertical, 10)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(V4ChatWallpaper())
        }
        .frame(width: Self.size.width, height: Self.size.height)
        .background(theme.colors.bg)
    }

    static var chat: ChatSummary {
        let preview = ChatMessagePreview(
            id: "e-last", content: "¡Gracias! 😍🎉 Nos vemos mañana 👋", messageType: .text, createdAt: nil,
            senderID: "ana", senderUsername: "525512349876", senderNickname: "Ana López"
        )
        return ChatSummary(
            roomID: "u-ana", displayName: "Ana López", roomType: .privateChat, unreadCount: 2,
            lastMessageID: preview.id, lastMessage: preview, lastMessagePreview: preview.content,
            lastMessageAt: V4ChatSnapshotData.at(20, 16, 12), friendUserID: "ana"
        )
    }

    static var messages: [ChatMessage] {
        let quote = try? JSONDecoder().decode(
            ChatMessageQuote.self,
            from: Data(#"{"id":"e1","room_id":"r","sender_id":"ana","sender_nickname":"Ana López","content":"¿Llegó mi pedido? 🙏","message_type":"text"}"#.utf8)
        )
        func text(_ id: String, _ sender: String, _ content: String, _ minute: Int, quote: ChatMessageQuote? = nil) -> ChatMessage {
            ChatMessage(
                id: id, roomID: "r", senderID: sender, senderName: sender == "ana" ? "Ana López" : "Lucía Gómez",
                content: content, messageType: .text, status: .read, timestamp: V4ChatSnapshotData.at(20, 16, minute),
                isDeleted: false, quotedMessage: quote
            )
        }
        return [
            text("e1", "ana", "¿Llegó mi pedido? 🙏", 1),
            text("e2", V4ChatSnapshotData.me, "¡Sí! Ya va en camino 🚚 llega mañana 😂😂", 2, quote: quote),
            text("e3", "ana", "Perfecto ❤️ eres la mejor 👍 🔥", 3),
            text("e4", V4ChatSnapshotData.me, "Sistema (no propios): 👍🏽 👨‍👩‍👧 🦄 · propios: 😎 🎉", 4),
            text("e5", "ana", "Un texto largo para ver cómo el emoji 😊 se alinea con la línea base cuando el párrafo se parte en varias líneas 😅 y sigue.", 5),
        ]
    }
}
