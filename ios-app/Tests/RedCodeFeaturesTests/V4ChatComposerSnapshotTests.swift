import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// v4 聊天第二部分 2b 快照（011 T027，不启动 Simulator）：表情面板、贴纸面板、附件面板、录音（按住 / 上滑取消 / 锁定）、
/// 大表情、贴纸消息、链接预览输入条与卡片，在 macOS 宿主上用 `ImageRenderer` 渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染与尺寸；
/// - `V4_CHAT_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照
///   （原型图由 docs/reviews/assets/2026-11-20-v4-chat-ios-2b/capture-prototype.mjs 生成）。
///
/// 自绘表情走 App 资产目录里的真实导出图（测试里改成按文件读取）；离屏渲染画不了 Lottie，大表情画静态大图。
/// 贴纸与链接封面是测试里生成的示意图（预先放进同步缓存）。
@MainActor
final class V4ChatComposerSnapshotTests: XCTestCase {
    enum Scene: String, CaseIterable {
        case emojiPanel = "emoji-panel"
        case stickerPanel = "sticker-panel"
        case attach
        case voiceHold = "voice-hold"
        case voiceCancel = "voice-cancel"
        case voiceLocked = "voice-locked"
        case bigEmoji = "big-emoji"
        case stickerMessages = "sticker-messages"
        case linkPreview = "link-preview"
    }

    static let size = CGSize(width: 390, height: 844)

    private var originalImageLoader: ((String) -> Image?)?

    override func setUp() async throws {
        RedCodeL10n.override = nil
        try await V4ChatSnapshotData.prepareMedia()
        try await V4ComposerFixtures.prepareStickers()
        originalImageLoader = V4EmojiAssets.imageLoader
        V4EmojiAssets.imageLoader = V4ComposerFixtures.emojiImageFromRepository
    }

    override func tearDown() async throws {
        if let originalImageLoader { V4EmojiAssets.imageLoader = originalImageLoader }
    }

    func testRenderComposerSnapshots() async throws {
        let directory = V4ChatSnapshotTests.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let fixtures = try await V4ComposerFixtures.make()
        var rendered: [String] = []
        for variant in V4ChatSnapshotTests.variants {
            for scene in Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme, fixtures: fixtures), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), Self.size.width * V4ChatSnapshotTests.scale)
                XCTAssertEqual(CGFloat(image.height), Self.size.height * V4ChatSnapshotTests.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered.append(name)
            }
        }
        XCTAssertEqual(rendered.count, V4ChatSnapshotTests.variants.count * Scene.allCases.count)
    }

    /// 表情面板画的是自绘图（不是系统字体）：把资产加载器换成“取不到图”后，面板区域的像素明显不同。
    func testEmojiPanelUsesExportedImagesAndRecordingStatesDiffer() async throws {
        let fixtures = try await V4ComposerFixtures.make()
        let theme = V4Theme(isDark: false)
        let drawn = try V4TestPixels(XCTUnwrap(Self.cgImage(.emojiPanel, theme: theme, fixtures: fixtures, scale: 1)))
        V4EmojiAssets.imageLoader = { _ in nil }
        let fallback = try V4TestPixels(XCTUnwrap(Self.cgImage(.emojiPanel, theme: theme, fixtures: fixtures, scale: 1)))
        V4EmojiAssets.imageLoader = V4ComposerFixtures.emojiImageFromRepository
        XCTAssertGreaterThan(drawn.differingPixels(from: fallback, in: CGRect(x: 0, y: 600, width: 390, height: 200)), 2_000)
        // 上滑取消时大麦克风变红；锁定后大麦克风收起、换成发送键与删除键。
        let hold = try V4TestPixels(XCTUnwrap(Self.cgImage(.voiceHold, theme: theme, fixtures: fixtures, scale: 1)))
        let cancel = try V4TestPixels(XCTUnwrap(Self.cgImage(.voiceCancel, theme: theme, fixtures: fixtures, scale: 1)))
        let locked = try V4TestPixels(XCTUnwrap(Self.cgImage(.voiceLocked, theme: theme, fixtures: fixtures, scale: 1)))
        XCTAssertGreaterThan(hold.differingPixels(from: cancel, in: CGRect(x: 290, y: 740, width: 96, height: 96)), 500)
        XCTAssertGreaterThan(hold.differingPixels(from: locked, in: CGRect(x: 0, y: 560, width: 390, height: 200)), 2_000)
    }

    static func cgImage(
        _ scene: Scene,
        theme: V4Theme,
        fixtures: V4ComposerFixtures,
        scale: CGFloat = V4ChatSnapshotTests.scale
    ) -> CGImage? {
        let view = V4ComposerScene(scene: scene, fixtures: fixtures)
            .frame(width: size.width, height: size.height)
            .background(theme.colors.bg)
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.v4ChatContentWidth, size.width)
            .environment(\.v4LinkPreviewServices, V4LinkPreviewServices(token: nil, imageStore: fixtures.linkImages, displayEnabled: true))
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

// MARK: - 数据

@MainActor
struct V4ComposerFixtures {
    let polls: PollController
    let hold: VoiceHoldRecorder
    let cancel: VoiceHoldRecorder
    let locked: VoiceHoldRecorder
    let linkImages: V4LinkPreviewImageStore
    let packs: [EmojiPack]

    static let me = V4ChatSnapshotData.me
    static let stickerDirectory = FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-chat-stickers", isDirectory: true)

    static func emojiImageFromRepository(_ name: String) -> Image? {
        let file = V4EmojiTests.repo
            .appendingPathComponent("ios-app/App/Assets.xcassets/V4Emoji/\(name).imageset/\(name)@3x.png")
        return NSImage(contentsOf: file).map(Image.init(nsImage:))
    }

    static func stickerKey(_ index: Int) -> String { "messages/r/sticker-\(index).png" }

    static let packs: [EmojiPack] = [
        EmojiPack(id: "p-gatos", name: "Gatitos", items: (0..<8).map { EmojiItem(id: "g\($0)", packID: "p-gatos", imageURL: "") }),
        EmojiPack(id: "p-ofertas", name: "Ofertas 67", items: (0..<4).map { EmojiItem(id: "o\($0)", packID: "p-ofertas", imageURL: "") }),
    ]

    /// 生成示意贴纸（彩色圆脸 + 眼睛 + 嘴，透明底）：面板缩略图放进 `V4StickerImageCache`，
    /// 消息里的贴纸按对象 key 放进本地预览缓存。
    static func prepareStickers() async throws {
        try FileManager.default.createDirectory(at: stickerDirectory, withIntermediateDirectories: true)
        let colors: [UInt32] = [0xFFC857, 0xFF8FA3, 0x7BD389, 0x6EC3F4, 0xB497F5, 0xFFA35C, 0x5DD3C0, 0xF27E7E]
        var all: [EmojiItem] = []
        for pack in packs { all += pack.items }
        for (index, item) in all.enumerated() {
            let url = stickerDirectory.appendingPathComponent("\(item.id).png")
            if !FileManager.default.fileExists(atPath: url.path) {
                try writeSticker(to: url, color: colors[index % colors.count], variant: index)
            }
            V4StickerImageCache.store(url, for: item)
        }
        for index in 0..<3 {
            let key = stickerKey(index)
            if LocalMediaPreviewCache.shared.cached(forKey: key) != nil { continue }
            let url = stickerDirectory.appendingPathComponent("msg-\(index).png")
            try writeSticker(to: url, color: colors[(index * 3) % colors.count], variant: index)
            _ = await LocalMediaPreviewCache.shared.load(fileURL: url, isVideo: false)
            LocalMediaPreviewCache.shared.alias(objectKey: key, to: url.absoluteString)
        }
    }

    private static func writeSticker(to url: URL, color hex: UInt32, variant: Int) throws {
        let side = 256
        guard let context = CGContext(
            data: nil, width: side, height: side, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else { throw CocoaError(.fileWriteUnknown) }
        let color = CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
        context.setFillColor(CGColor(gray: 1, alpha: 1))
        context.fillEllipse(in: CGRect(x: 12, y: 12, width: 232, height: 232))
        context.setFillColor(color)
        context.fillEllipse(in: CGRect(x: 22, y: 22, width: 212, height: 212))
        context.setFillColor(CGColor(gray: 0.15, alpha: 1))
        context.fillEllipse(in: CGRect(x: 78, y: 136, width: 26, height: 34))
        context.fillEllipse(in: CGRect(x: 152, y: 136, width: 26, height: 34))
        context.setLineWidth(10)
        context.setLineCap(.round)
        context.setStrokeColor(CGColor(gray: 0.15, alpha: 1))
        context.addArc(center: CGPoint(x: 128, y: 112), radius: variant % 2 == 0 ? 42 : 30, startAngle: .pi * 1.15, endAngle: .pi * 1.85, clockwise: false)
        context.strokePath()
        guard let image = context.makeImage(),
              let destination = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
            throw CocoaError(.fileWriteUnknown)
        }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination) else { throw CocoaError(.fileWriteUnknown) }
    }

    static func make() async throws -> V4ComposerFixtures {
        let polls = try await V4ChatSnapshotData.makePollController()
        let hold = try await recording()
        let cancel = try await recording()
        cancel.dragChanged(translationY: -120)
        let locked = try await recording()
        locked.lock()
        let store = V4LinkPreviewImageStore(api: nil)
        store.store(try coverPNG(width: 800, height: 420, top: 0xFF6B6B, bottom: 0xFFD166), for: "link_previews/ab/cover.jpg")
        store.store(try coverPNG(width: 300, height: 300, top: 0x4D96FF, bottom: 0x6BCB77), for: "link_previews/cd/square.jpg")
        return V4ComposerFixtures(polls: polls, hold: hold, cancel: cancel, locked: locked, linkImages: store, packs: packs)
    }

    private static func recording() async throws -> VoiceHoldRecorder {
        let recorder = VoiceHoldRecorder(recorder: SnapshotVoiceRecorder(), tickInterval: 3_600, permissionStatus: { .granted }, clock: { 0 })
        recorder.press()
        for _ in 0..<200 where recorder.phase != .recording { try await Task.sleep(nanoseconds: 5_000_000) }
        return recorder
    }

    private static func coverPNG(width: Int, height: Int, top: UInt32, bottom: UInt32) throws -> Data {
        guard let context = CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else { throw CocoaError(.fileWriteUnknown) }
        func color(_ hex: UInt32) -> CGColor {
            CGColor(srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255, blue: CGFloat(hex & 0xFF) / 255, alpha: 1)
        }
        let gradient = CGGradient(colorsSpace: CGColorSpace(name: CGColorSpace.sRGB), colors: [color(top), color(bottom)] as CFArray, locations: [0, 1])!
        context.drawLinearGradient(gradient, start: CGPoint(x: 0, y: height), end: CGPoint(x: width, y: 0), options: [])
        context.setFillColor(CGColor(gray: 1, alpha: 0.85))
        context.fillEllipse(in: CGRect(x: width / 2 - height / 5, y: height / 2 - height / 5, width: height * 2 / 5, height: height * 2 / 5))
        guard let image = context.makeImage() else { throw CocoaError(.fileWriteUnknown) }
        let data = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(data, UTType.png.identifier as CFString, 1, nil) else { throw CocoaError(.fileWriteUnknown) }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination) else { throw CocoaError(.fileWriteUnknown) }
        return data as Data
    }

    // MARK: 消息

    private static func at(_ hour: Int, _ minute: Int) -> Date { V4ChatSnapshotData.at(20, hour, minute) }

    private static func message(
        _ id: String, from sender: String, _ content: String, _ hour: Int, _ minute: Int,
        type: ChatMessageType = .text, parts: [ChatMessagePart] = [], status: ChatMessageStatus? = .sent,
        quote: ChatMessageQuote? = nil, reactions: [MessageReactionSummary] = [], raw: ChatMessageRawPayload? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r", senderID: sender, senderName: V4ChatSnapshotData.senderNames[sender] ?? sender,
            content: content, messageType: type, status: status, timestamp: at(hour, minute),
            quotedMessage: quote, parts: parts, reactions: reactions, rawPayload: raw
        )
    }

    private static func sticker(_ id: String, from sender: String, index: Int, _ hour: Int, _ minute: Int,
                                status: ChatMessageStatus? = .sent, raw: ChatMessageRawPayload? = nil,
                                reactions: [MessageReactionSummary] = []) -> ChatMessage {
        message(id, from: sender, "[Sticker]", hour, minute, type: .image, parts: [
            ChatMessagePart(
                position: 0, partType: .image,
                attachment: ChatMessageAttachment(key: stickerKey(index), mimeType: "image/png", width: 256, height: 256),
                extra: ChatMessagePart.Extra(pollID: nil, sticker: ChatStickerRef(packID: "p-gatos", itemID: "g\(index)"))
            ),
        ], status: status, reactions: reactions, raw: raw)
    }

    /// 私聊：原型 u-ana 的结尾几条 + 自绘表情回应。
    static var privateTail: [ChatMessage] {
        [
            message("c-1", from: "ana", "Hola, ¿ya salió mi pedido de hoy?", 15, 40),
            message("c-2", from: me, "¡Sí! Va en camino, llega mañana.", 15, 41, status: .read,
                    reactions: [MessageReactionSummary(reactionKey: "👍", count: 1, hasSelf: false)]),
            message("c-3", from: "ana", "¡Qué rápido! Muchas gracias", 15, 42,
                    reactions: [MessageReactionSummary(reactionKey: "❤️", count: 1, hasSelf: true), MessageReactionSummary(reactionKey: "😂", count: 2, hasSelf: false)]),
        ]
    }

    static var bigEmojiMessages: [ChatMessage] {
        [
            message("e-1", from: "ana", "Ya me llegó el paquete", 15, 40),
            message("e-2", from: "ana", "😍", 15, 42),
            message("e-3", from: me, "🎉🎉🎉", 15, 43, status: .read),
            message("e-4", from: "ana", "👍 ❤️", 15, 44),
            message("e-5", from: me, "😂😂😂😂", 15, 45, status: .read),
            message("e-6", from: me, "🙏", 15, 46, status: .sending),
        ]
    }

    static var stickerMessages: [ChatMessage] {
        let forwarded = ChatMessageRawPayload(json: .object([
            "id": .string("st-fwd"),
            "forward_message": .object([
                "message_id": .string("x1"), "room_id": .string("r0"), "sender_id": .string("carlos"),
                "sender_nickname": .string("Carlos Ruiz"),
            ]),
        ]))
        let quote = ChatMessageQuote(id: "st-1", roomID: "r", senderID: "sofia", senderName: "Sofía Hernández", content: "[Sticker]", messageType: .image)
        return [
            message("st-0", from: "beto", "¿Llegaron las ofertas de hoy?", 16, 0),
            sticker("st-1", from: "sofia", index: 0, 16, 1),
            sticker("st-2", from: "sofia", index: 1, 16, 1, reactions: [MessageReactionSummary(reactionKey: "😂", count: 3, hasSelf: true)]),
            message("st-3", from: me, "Jajaja, ¡me encanta!", 16, 2, status: .read, quote: quote),
            sticker("st-4", from: me, index: 2, 16, 3, status: .read),
            sticker("st-5", from: "beto", index: 1, 16, 4, raw: forwarded),
        ]
    }

    static var linkMessages: [ChatMessage] {
        func link(_ id: String, from sender: String, _ text: String, _ minute: Int, _ snapshot: ChatLinkPreviewSnapshot, status: ChatMessageStatus? = .sent) -> ChatMessage {
            message(id, from: sender, text, 16, minute, parts: [
                ChatMessagePart(position: 0, partType: .text, text: text, extra: ChatMessagePart.Extra(pollID: nil, linkPreview: snapshot)),
            ], status: status)
        }
        return [
            link("l-1", from: "admin", "🧧 ¡Lluvia de sobres rojos! Entra aquí: https://www.67mall.com/pages/activity/redEnvelope/index?code=FJy0Em", 14,
                 ChatLinkPreviewSnapshot(url: "https://www.67mall.com/pages/activity/redEnvelope/index?code=FJy0Em",
                                         title: "Lluvia de sobres rojos — 67 Mall",
                                         description: "Participa hoy de 20:00 a 22:00 y gana cupones de hasta $500 MXN en tu próxima compra.",
                                         siteName: "67 Mall", imageKey: "link_previews/ab/cover.jpg", imageWidth: 800, imageHeight: 420)),
            link("l-2", from: me, "Mira el catálogo: https://catalogo.67mall.com/noviembre", 15,
                 ChatLinkPreviewSnapshot(url: "https://catalogo.67mall.com/noviembre", title: "Catálogo de noviembre",
                                         description: "Electrónica, hogar y belleza con envío gratis.",
                                         imageKey: "link_previews/cd/square.jpg", imageWidth: 300, imageHeight: 300), status: .read),
            link("l-3", from: "ana", "https://soporte.67mall.com/envios", 16,
                 ChatLinkPreviewSnapshot(url: "https://soporte.67mall.com/envios", title: "Tiempos de envío", siteName: "Soporte 67 Mall")),
        ]
    }
}

@MainActor
private final class SnapshotVoiceRecorder: VoiceRecording {
    func start() async throws {}
    func stop() throws -> PreparedUploadFile { throw VoiceMediaError.notRecording }
    func cancel() {}
}

// MARK: - 场景

struct V4ComposerScene: View {
    let scene: V4ChatComposerSnapshotTests.Scene
    let fixtures: V4ComposerFixtures

    @Environment(\.v4Theme) private var theme
    @State private var emojiTab: V4EmojiPanelTab = .emoji
    private var me: String { V4ComposerFixtures.me }

    var body: some View {
        switch scene {
        case .emojiPanel: chat(messages: V4ComposerFixtures.privateTail, group: false) { composer(draft: "Gracias 😊", panel: .emoji) }
        case .stickerPanel: chat(messages: V4ComposerFixtures.privateTail, group: false) { composer(draft: "", panel: .sticker) }
        case .attach:
            chat(messages: V4ComposerFixtures.stickerMessages, group: true) { composer(draft: "") }
                .overlay {
                    V4AttachSheet(
                        tab: .constant(.photos), showsPoll: true, sendOriginal: .constant(false), enabled: true,
                        onPickPhotos: {}, onPickFiles: {}, onClose: {}
                    ) { EmptyView() }
                }
        case .voiceHold: voice(fixtures.hold)
        case .voiceCancel: voice(fixtures.cancel)
        case .voiceLocked: voice(fixtures.locked)
        case .bigEmoji: chat(messages: V4ComposerFixtures.bigEmojiMessages, group: false) { composer(draft: "") }
        case .stickerMessages: chat(messages: V4ComposerFixtures.stickerMessages, group: true) { composer(draft: "") }
        case .linkPreview:
            chat(messages: V4ComposerFixtures.linkMessages, group: true) {
                VStack(spacing: 8) {
                    V4LinkPreviewComposerBar(
                        resolution: LinkPreviewResolution(
                            status: .ok, url: "https://www.67mall.com/pedidos", title: "Mis pedidos — 67 Mall",
                            description: "Consulta el estado de tus pedidos y descarga tus facturas.", siteName: "67 Mall",
                            previewToken: "t"
                        ),
                        onClose: {}
                    )
                    composerRow(draft: "Sigue tu pedido en https://www.67mall.com/pedidos")
                }
                .padding(.horizontal, 10)
                .padding(.top, 6)
                .padding(.bottom, 26)
            }
        }
    }

    private func voice(_ recorder: VoiceHoldRecorder) -> some View {
        chat(messages: V4ComposerFixtures.privateTail, group: false) { composer(draft: "") }
            .overlay { V4VoiceRecordingOverlay(recorder: recorder, frozenElapsed: 3.4) }
    }

    private func chat<Bottom: View>(messages: [ChatMessage], group: Bool, @ViewBuilder bottom: () -> Bottom) -> some View {
        let items = V4ChatTimeline.build(
            messages: messages, currentUserID: me, isGroup: group, unreadAnchorID: nil,
            pollsAvailable: true, calendar: V4ChatSnapshotData.calendar
        ) { _ in RedCodeL10n.string("chat_today") }
        return VStack(spacing: 0) {
            theme.colors.bg.frame(height: V4ChatSnapshotScene.statusBarHeight)
            header(group: group)
            VStack(spacing: 0) {
                ForEach(items) { item in
                    switch item {
                    case .day(_, let label):
                        V4ChatPill(text: label).padding(.horizontal, V4BubbleMetrics.listPadding)
                    case .unreadSeparator:
                        V4UnreadSeparator()
                    case .message(let message, let layout):
                        bubble(message, layout: layout, group: group)
                            .padding(.horizontal, V4BubbleMetrics.listPadding)
                            .padding(.vertical, 1)
                    }
                }
            }
            .padding(.bottom, 6)
            .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .bottom)
            .clipped()
            bottom()
        }
        .background(V4ChatWallpaper())
    }

    private func header(group: Bool) -> some View {
        V4TopBar(style: .bordered, leading: {
            V4BarButton(.back(count: 3)) {}
        }, center: {
            V4ChatHeaderTitle(title: group ? "Grupo Oficial de 67 Mall" : "Ana López", isMuted: false) {
                if group {
                    V4ChatHeaderSubtitle(text: RedCodeL10n.format("group_member_count", 1_283))
                } else {
                    V4ChatHeaderSubtitle(text: RedCodeL10n.string("presence_online"), isOnline: true)
                }
            }
        }, trailing: {
            V4BarButtonLabel(icon: "search")
            V4Avatar(name: group ? "Grupo Oficial de 67 Mall" : "Ana López", colorIndex: group ? 2 : 1, size: 36)
        })
    }

    private func composerRow(draft: String, emojiActive: Bool = false) -> some View {
        HStack(alignment: .bottom, spacing: 8) {
            V4ComposerRoundButton(icon: "clip", label: "", identifier: "composer-more") {}
            V4ComposerCapsule(emojiActive: emojiActive, onEmoji: {}) { V4ComposerStaticInput(text: draft) }
            if draft.isEmpty {
                V4ComposerRoundButton(icon: "mic", label: "", identifier: "composer-voice") {}
            } else {
                V4ComposerRoundButton(icon: "send", label: "", identifier: "send", filled: true) {}
            }
        }
    }

    @ViewBuilder
    private func composer(draft: String, panel: V4EmojiPanelTab? = nil) -> some View {
        if let panel {
            VStack(spacing: 8) {
                composerRow(draft: draft, emojiActive: true)
                    .padding(.horizontal, 10)
                    .padding(.top, 6)
                V4EmojiPanel(
                    tab: .constant(panel),
                    recentEmoji: V4EmojiCatalog.defaultRecent,
                    stickers: V4StickerPanelModel(packs: fixtures.packs, recentKeys: ["p-gatos/g3", "p-ofertas/o1", "p-gatos/g0"]),
                    isLoadingStickers: false,
                    resolveSticker: nil,
                    onEmoji: { _ in },
                    onBackspace: {},
                    onSticker: { _ in },
                    onAddStickers: {}
                )
            }
        } else {
            composerRow(draft: draft)
                .padding(.horizontal, 10)
                .padding(.top, 6)
                .padding(.bottom, 26)
        }
    }

    private func bubble(_ message: ChatMessage, layout: V4MessageLayout?, group: Bool) -> MessageBubble {
        let data = V4ChatSnapshotData.self
        return MessageBubble(
            message: message,
            isSelf: message.senderID == me,
            roomID: "r",
            token: nil,
            mediaAPI: nil,
            attachmentCache: nil,
            pollController: fixtures.polls,
            resolveAttachment: nil,
            resolveThumbnail: nil,
            onReactionTap: nil,
            currentUserID: me,
            isGroup: group,
            senderDisplayName: data.senderNames[message.senderID],
            quoteSenderName: { data.senderNames[$0.senderID] ?? $0.senderName },
            layout: layout,
            senderRoleLabel: (layout?.showsSenderName ?? false) && message.senderID == "admin" ? RedCodeL10n.string("v4_chat_role_admin") : nil,
            currentUserName: "Lucía Gómez",
            forwardText: message.forwardSource.map { V4ForwardLabel.text(for: $0, remarks: [:], profileAdminOnly: false) }
        )
    }
}
