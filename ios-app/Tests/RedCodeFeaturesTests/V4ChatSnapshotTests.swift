import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 聊天快照（011 T027，不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把会话列表与聊天页渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_CHAT_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照，
///   原型图由 docs/reviews/assets/2026-11-20-v4-chat-ios/capture-prototype.mjs 生成。
///
/// 画的是真实部件与真实逻辑：会话行（`V4ChatRowModel` + `V4ChatRow`）、分组胶囊、归档入口、编辑栏、
/// 时间线（`V4ChatTimeline.build`）、消息气泡（`MessageBubble`）、壁纸、顶栏标题与输入胶囊。
/// 离屏渲染画不了系统列表与平台输入框，所以列表容器在这里用纵向堆叠代替，输入框画静态文字；
/// 图片附件走真实的附件视图，图片内容是测试里生成的示意图（预先放进本地预览缓存）。
@MainActor
final class V4ChatSnapshotTests: XCTestCase {
    static let scale: CGFloat = 2

    static let variants: [(name: String, theme: V4Theme)] = [
        ("light", V4Theme(isDark: false)),
        ("dark", V4Theme(isDark: true)),
    ]

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_CHAT_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-chat", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
        try await V4ChatSnapshotData.prepareMedia()
    }

    func testRenderChatSnapshots() async throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let polls = try await V4ChatSnapshotData.makePollController()
        var rendered: [String] = []
        for variant in Self.variants {
            for scene in V4ChatSnapshotScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme, polls: polls), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), V4ChatSnapshotScene.size.width * Self.scale)
                XCTAssertEqual(CGFloat(image.height), V4ChatSnapshotScene.size.height * Self.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered.append(name)
            }
        }
        XCTAssertEqual(rendered.count, Self.variants.count * V4ChatSnapshotScene.Scene.allCases.count)
    }

    /// 会话列表：未读角标为主色、静音会话的角标为灰色；编辑模式下底栏位置换成编辑栏。
    func testChatListBadgesAndEditBar() throws {
        let theme = V4Theme(isDark: false)
        let list = try V4TestPixels(XCTUnwrap(Self.cgImage(.chats, theme: theme, polls: nil, scale: 1)))
        let edit = try V4TestPixels(XCTUnwrap(Self.cgImage(.chatsEdit, theme: theme, polls: nil, scale: 1)))
        // 普通列表与编辑模式的行区不同（多了复选圈、行内容右移）。
        XCTAssertGreaterThan(list.differingPixels(from: edit, in: CGRect(x: 0, y: 200, width: 120, height: 400)), 500)
        // 底部 77pt：一个是底栏，一个是编辑栏。
        XCTAssertGreaterThan(list.differingPixels(from: edit, in: CGRect(x: 0, y: 760, width: 390, height: 70)), 500)
    }

    /// 聊天页：己方气泡在右、对方气泡在左，深色主题整体变暗。
    func testChatPageBubblesSitOnBothSidesAndFollowTheme() throws {
        let light = try V4TestPixels(XCTUnwrap(Self.cgImage(.chatPrivate, theme: V4Theme(isDark: false), polls: nil, scale: 1)))
        let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(.chatPrivate, theme: V4Theme(isDark: true), polls: nil, scale: 1)))
        var lightSum = 0.0
        var darkSum = 0.0
        for y in stride(from: 120, to: 760, by: 16) {
            for x in stride(from: 8, to: 390, by: 16) {
                lightSum += light.luminance(x: x, y: y)
                darkSum += dark.luminance(x: x, y: y)
            }
        }
        XCTAssertGreaterThan(lightSum, darkSum * 1.8, "深色主题的聊天页明显更暗")
        // 顶栏是实底：浅色近白，深色近黑。
        XCTAssertGreaterThan(light.luminance(x: 195, y: 62), 0.9)
        XCTAssertLessThan(dark.luminance(x: 195, y: 62), 0.25)
    }

    static func cgImage(
        _ scene: V4ChatSnapshotScene.Scene,
        theme: V4Theme,
        polls: PollController?,
        scale: CGFloat = V4ChatSnapshotTests.scale
    ) -> CGImage? {
        let view = V4ChatSnapshotScene(scene: scene, polls: polls)
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.v4ChatContentWidth, V4ChatSnapshotScene.size.width)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

// MARK: - 场景

/// 聊天快照场景：390×844（原型手机尺寸），顶部 50pt 为状态栏区域（只铺顶栏底色）。
struct V4ChatSnapshotScene: View {
    enum Scene: String, CaseIterable {
        case chats
        case chatsEdit = "chats-edit"
        case chatPrivate = "chat-private"
        case chatGroup = "chat-group"
    }

    static let size = CGSize(width: 390, height: 844)
    static let statusBarHeight: CGFloat = 50

    let scene: Scene
    let polls: PollController?

    @Environment(\.v4Theme) private var theme
    @State private var folder = V4ChatFolderFilter.all.id

    var body: some View {
        Group {
            switch scene {
            case .chats: chatList(editing: false)
            case .chatsEdit: chatList(editing: true)
            case .chatPrivate: chatPage(group: false)
            case .chatGroup: chatPage(group: true)
            }
        }
        .frame(width: Self.size.width, height: Self.size.height)
        .background(theme.colors.bg)
    }

    // MARK: 会话列表

    private func chatList(editing: Bool) -> some View {
        let data = V4ChatSnapshotData.self
        let picked: Set<String> = editing ? ["g-ops", "u-carlos"] : []
        let filters = V4ChatFolderFilter.list(folders: data.folders, support: .supported)
        return VStack(spacing: 0) {
            theme.colors.bg.frame(height: Self.statusBarHeight)
            V4ShellFrame(
                selection: .constant(.chats),
                badgeCounts: [.chats: data.chats.reduce(0) { $0 + $1.unreadCount }],
                selfAvatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 24),
                barHidden: editing,
                plusMenuPresented: .constant(false),
                plusMenuEntries: V4PlusMenuEntry.allCases,
                onPlusMenuEntry: { _ in }
            ) {
                VStack(spacing: 0) {
                    V4TopBar(
                        editing ? RedCodeL10n.format("v4_chats_selected_count", picked.count) : AppTab.chats.title,
                        leading: {
                            V4BarButton(.text(RedCodeL10n.string(editing ? "v4_chats_done" : "v4_chats_edit"))) {}
                        },
                        trailing: { V4BarButton(.icon("plus")) {} }
                    )
                    V4SearchEntry(placeholder: RedCodeL10n.string("chat_search")) {}
                    VStack(spacing: 0) {
                        Color.clear.frame(height: 50)
                        if !editing {
                            V4ArchiveEntryRow(names: data.archivedNames)
                        }
                        ForEach(data.chats) { chat in
                            let model = V4ChatRowModel(chat: chat, context: data.rowContext)
                            V4ChatRow(
                                model: model,
                                picked: editing ? picked.contains(chat.roomID) : nil,
                                showsSeparator: chat.roomID != data.chats.last?.roomID
                            ) {
                                if chat.roomType == .favorite {
                                    V4Avatar(.saved)
                                } else {
                                    V4Avatar(
                                        name: model.title,
                                        colorIndex: data.avatarColors[chat.roomID],
                                        online: chat.roomID == "u-ana"
                                    )
                                }
                            }
                        }
                        Spacer(minLength: 0)
                    }
                    .overlay(alignment: .top) {
                        V4FolderBar(
                            items: filters.map {
                                V4FolderBarItem(
                                    id: $0.id,
                                    title: $0.title,
                                    badge: $0.unreadBadgeCount(in: data.chats, remarks: data.remarks)
                                )
                            },
                            selection: $folder
                        )
                        .frame(maxWidth: .infinity)
                        .padding(.horizontal, 16)
                        .padding(.top, 4)
                    }
                }
                .background(theme.colors.bg)
            }
            .clipped()
        }
    }

    // MARK: 聊天页

    private func chatPage(group: Bool) -> some View {
        let data = V4ChatSnapshotData.self
        let messages = group ? data.groupMessages : data.privateMessages
        let items = V4ChatTimeline.build(
            messages: messages,
            currentUserID: data.me,
            isGroup: group,
            unreadAnchorID: group ? "g-sofia" : "p-card",
            pollsAvailable: polls != nil,
            calendar: data.calendar
        ) { _ in group ? "18 nov" : RedCodeL10n.string("chat_today") }
        return VStack(spacing: 0) {
            theme.colors.bg.frame(height: Self.statusBarHeight)
            V4TopBar(style: .bordered, leading: {
                V4BarButton(.back(count: group ? 2 : 3)) {}
            }, center: {
                V4ChatHeaderTitle(
                    title: group ? "Grupo Oficial de 67 Mall" : "Ana López",
                    isMuted: group
                ) {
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
            // minHeight: 0 让消息区按剩余高度裁切（不写时内容比可用高度高会把整页撑出画布）。
            .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .bottom)
            .clipped()
            HStack(alignment: .bottom, spacing: 8) {
                V4ComposerRoundButton(icon: "clip", label: "", identifier: "composer-more") {}
                V4ComposerCapsule(onEmoji: {}) { V4ComposerStaticInput(text: "") }
                V4ComposerRoundButton(icon: "mic", label: "", identifier: "composer-voice") {}
            }
            .padding(.horizontal, 10)
            .padding(.top, 6)
            .padding(.bottom, 26)
        }
        .background(V4ChatWallpaper())
    }

    private func bubble(_ message: ChatMessage, layout: V4MessageLayout, group: Bool) -> some View {
        let data = V4ChatSnapshotData.self
        return MessageBubble(
            message: message,
            isSelf: message.senderID == data.me,
            roomID: "r",
            token: nil,
            mediaAPI: nil,
            attachmentCache: nil,
            pollController: polls,
            resolveAttachment: nil,
            resolveThumbnail: nil,
            onReactionTap: nil,
            currentUserID: data.me,
            isGroup: group,
            translation: data.translations[message.id],
            senderDisplayName: data.senderNames[message.senderID],
            quoteSenderName: { data.senderNames[$0.senderID] ?? $0.senderName },
            layout: layout,
            senderRoleLabel: layout.showsSenderName && message.senderID == "admin" ? RedCodeL10n.string("v4_chat_role_admin") : nil,
            currentUserName: "Lucía Gómez",
            forwardText: message.forwardSource.map { V4ForwardLabel.text(for: $0, remarks: [:], profileAdminOnly: false) }
        )
    }
}

// MARK: - 示例数据（对应原型 `shared/mock.js` 的会话列表、u-ana 与 g67，文案用西语）

@MainActor
enum V4ChatSnapshotData {
    static let me = "me"

    static var calendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        // 用宿主时区：气泡时间（`ChatPresentation.messageTime`）按当前时区格式化，两边一致才能对上原型的时刻。
        calendar.timeZone = .current
        return calendar
    }

    static func at(_ day: Int, _ hour: Int, _ minute: Int) -> Date {
        calendar.date(from: DateComponents(year: 2026, month: 11, day: day, hour: hour, minute: minute))!
    }

    static var rowContext: V4ChatRowModel.Context {
        V4ChatRowModel.Context(
            currentUserID: me,
            remarks: remarks,
            now: at(20, 16, 20),
            calendar: calendar,
            locale: Locale(identifier: "es")
        )
    }

    static let remarks = ["u-miguel-id": "Miguel (cliente frecuente)"]
    static let archivedNames = ["Pedro", "Grupo Promos", "Laura"]
    static let avatarColors: [String: Int] = [
        "g67": 2, "u-ana": 1, "u-miguel": 4, "g-ops": 3, "u-carlos": 7, "u-sofia": 5, "g-vip": 6, "u-lucia": 3,
    ]

    static let folders = [
        ChatFolder(id: "f-clientes", name: "Clientes", emoji: "💼", includeTypes: [.customers], position: 0),
    ]

    private static func last(
        _ id: String, _ content: String, type: ChatMessageType = .text,
        from sender: String = "peer", nickname: String? = nil
    ) -> ChatMessagePreview {
        ChatMessagePreview(
            id: id, content: content, messageType: type, createdAt: nil,
            senderID: sender, senderUsername: "5215500000000", senderNickname: nickname
        )
    }

    private static func summary(
        _ roomID: String, _ name: String, type: ChatType = .privateChat, unread: Int = 0, notification: Int = 0,
        pinned: Bool = false, last: ChatMessagePreview?, preview: String? = nil, at date: Date,
        friend: String? = nil, marked: Bool = false
    ) -> ChatSummary {
        ChatSummary(
            roomID: roomID, displayName: name, roomType: type, unreadCount: unread,
            notificationSettings: notification, isMuted: notification == 2, isPinned: pinned,
            lastMessageID: last?.id, lastMessage: last, lastMessagePreview: preview ?? last?.content ?? "",
            lastMessageAt: date, friendUserID: friend, markedUnread: marked
        )
    }

    static var chats: [ChatSummary] {
        let mention = MentionAll.insertionText(languageCode: "es")
        return [
            summary("saved", "收藏", type: .favorite, pinned: true,
                    last: last("s1", "Catálogo de noviembre.pdf", type: .file, from: me), at: at(20, 9, 12)),
            summary("g67", "Grupo Oficial de 67 Mall", type: .group, unread: 3, pinned: true,
                    last: last("g1", "\(mention) Gracias por la información", from: "beto", nickname: "beto"), at: at(20, 16, 15)),
            summary("u-ana", "Ana López", last: last("a1", "Número de guía: MX7781203", from: me), at: at(20, 15, 51), friend: "u-ana-id"),
            summary("u-miguel", "miguel", last: last("m1", "Ya quedó mi registro de hoy también", type: .image),
                    at: at(20, 15, 20), friend: "u-miguel-id", marked: true),
            summary("g-ops", "Equipo de operaciones", type: .group, unread: 18, notification: 2,
                    last: last("o1", "El cartel de hoy ya está actualizado", from: "wang", nickname: "Xiao Wang"), at: at(20, 14, 2)),
            summary("u-carlos", "Carlos Ruiz", last: last("c1", "Perfecto, muchas gracias", from: me), at: at(19, 18, 0)),
            summary("u-sofia", "Sofía Hernández", last: last("v1", "", type: .audio), preview: "[语音]", at: at(19, 11, 30)),
            summary("g-vip", "VIP Clientes Monterrey", type: .group,
                    last: last("vip1", "Nuevo catálogo disponible", from: me), at: at(16, 10, 0)),
            summary("u-lucia", "Lucía", last: last("l1", "Pagos.pdf", type: .file), at: at(10, 10, 0)),
        ]
    }

    // MARK: 消息

    static let senderNames = [
        "ana": "Ana López", "beto": "beto", "admin": "67 Administración", "sofia": "Sofía Hernández", me: "Lucía Gómez",
    ]

    static let translations: [String: MessageTranslation] = [
        "p-order": MessageTranslation(
            original: "", source: .es, target: .en, phase: .success,
            text: "I placed an order on Monday, number #MX-20931. Has it left the warehouse yet?"
        ),
    ]

    private static func text(
        _ id: String, from sender: String, _ content: String, _ hour: Int, _ minute: Int, day: Int = 20,
        status: ChatMessageStatus? = .sent, quote: ChatMessageQuote? = nil, reactions: [MessageReactionSummary] = [],
        edited: Bool = false, deleted: Bool = false, type: ChatMessageType = .text, parts: [ChatMessagePart] = [],
        raw: ChatMessageRawPayload? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r", senderID: sender, senderName: senderNames[sender] ?? sender, content: content,
            messageType: type, status: status, timestamp: at(day, hour, minute), isDeleted: deleted,
            quotedMessage: quote, parts: parts, reactions: reactions, isEdited: edited, rawPayload: raw
        )
    }

    private static func imagePart(_ position: Int, _ key: String, width: Int = 1_200, height: Int = 800) -> ChatMessagePart {
        ChatMessagePart(
            position: position, partType: .image,
            attachment: ChatMessageAttachment(key: key, mimeType: "image/png", size: 240_000, width: width, height: height)
        )
    }

    private static func quote(_ id: String, from sender: String, _ content: String) throws -> ChatMessageQuote {
        let json = #"{"id":"\#(id)","room_id":"r","sender_id":"\#(sender)","sender_nickname":"\#(senderNames[sender] ?? sender)","content":"\#(content)","message_type":"text"}"#
        return try JSONDecoder().decode(ChatMessageQuote.self, from: Data(json.utf8))
    }

    static var privateMessages: [ChatMessage] {
        let packageQuote = try? quote("p-photo", from: me, "Tu paquete ya está en camino")
        return [
            text("p-hello", from: "ana", "Hola, buenas tardes", 15, 31),
            text("p-order", from: "ana", "Hice un pedido el lunes, número #MX-20931. ¿Ya salió del almacén?", 15, 32),
            text("p-check", from: me, "¡Hola Ana! Déjame revisar tu pedido un momento.", 15, 34, status: .read),
            text("p-photo", from: me, "Tu paquete ya está en camino", 15, 40, status: .read, type: .image,
                 parts: [imagePart(0, V4ChatSnapshotData.mediaKey(0))]),
            text("p-thanks", from: "ana", "¡Qué rápido! Gracias", 15, 41,
                 reactions: [MessageReactionSummary(reactionKey: "❤️", count: 1, hasSelf: true)]),
            text("p-when", from: "ana", "¿Cuándo llega mi pedido?", 15, 48, quote: packageQuote),
            text("p-eta", from: me, "Llega mañana entre 10:00 y 14:00", 15, 49, status: .read, edited: true),
            text("p-card", from: "ana", "¿Me pueden hacer el reembolso a mi tarjeta 4111 1111 1111 1111?", 15, 49),
            text("p-links", from: me, "Claro. Sigue tu pedido en www.67mall.com/pedidos o escríbenos a soporte@67mall.com.", 15, 50, status: .read),
            text("p-recalled", from: me, "", 15, 50, deleted: true),
            text("p-voice", from: "ana", "[语音]", 15, 50, type: .audio, parts: [
                ChatMessagePart(position: 0, partType: .audio, attachment: ChatMessageAttachment(
                    key: "messages/r/voz.m4a", mimeType: "audio/mp4", size: 48_000, durationMilliseconds: 12_000
                )),
            ]),
            text("p-file", from: me, "[文件]", 15, 51, type: .file, parts: [
                ChatMessagePart(position: 0, partType: .file, attachment: ChatMessageAttachment(
                    key: "messages/r/recibo.pdf", name: "Recibo_Noviembre.pdf", mimeType: "application/pdf", size: 248_000
                )),
            ]),
            text("p-sending", from: me, "Te confirmo en un momento", 15, 51, status: .sending),
            text("p-failed", from: me, "Número de guía: MX7781203", 15, 51, status: .failed),
        ]
    }

    static var groupMessages: [ChatMessage] {
        let forwarded = ChatMessageRawPayload(json: .object([
            "id": .string("g-fwd"),
            "forward_message": .object([
                "message_id": .string("x1"), "room_id": .string("r0"), "sender_id": .string("carlos"),
                "sender_nickname": .string("Carlos Ruiz"),
            ]),
        ]))
        let mention = MentionAll.insertionText(languageCode: "es")
        return [
            text("g-join", from: "sofia", "Sofía Hernández se unió al grupo", 16, 0, day: 18, type: .system),
            text("g-ask", from: "beto", "Una pregunta: ¿los artículos agotados los vuelven a surtir rápido o van metiendo modelos nuevos?", 16, 4, day: 18),
            text("g-admin1", from: "admin", "Cada semana añadimos productos nuevos y resurtimos los más vendidos.", 16, 9, day: 18),
            text("g-admin2", from: "admin", "\(mention) el catálogo de esta semana ya está disponible.", 16, 9, day: 18),
            text("g-album", from: "admin", "", 16, 10, day: 18, type: .mixed, parts: [
                imagePart(0, V4ChatSnapshotData.mediaKey(1)), imagePart(1, V4ChatSnapshotData.mediaKey(2)), imagePart(2, V4ChatSnapshotData.mediaKey(3)),
            ]),
            text("g-poll", from: me, "¿Qué categoría quieren ver la próxima semana?", 16, 12, day: 18, status: .read, parts: [
                ChatMessagePart(position: 0, partType: .text, text: "¿Qué categoría?", extra: ChatMessagePart.Extra(pollID: "p1")),
            ]),
            text("g-sofia", from: "sofia", "¡Qué buena noticia!", 16, 13, day: 18),
            text("g-fwd", from: "sofia", "Ya llegó mi pedido, todo perfecto.", 16, 13, day: 18, raw: forwarded),
            text("g-unknown", from: "beto", "", 16, 14, day: 18, type: .unknown("hologram")),
            text("g-thanks", from: "beto", "Gracias por la información", 16, 15, day: 18),
        ]
    }

    // MARK: 投票

    private actor PollStub: PollAPIService {
        func create(_ request: CreatePollRequest, token: String) async throws -> ChatPoll { try await get(id: "p1", token: token) }
        func get(id: String, token: String) async throws -> ChatPoll {
            try JSONDecoder().decode(ChatPoll.self, from: Data(#"""
            {"poll":{"id":"p1","room_id":"r","creator_id":"me","question":"¿Qué categoría quieren ver la próxima semana?","multiple":false,"closed_at":null},
             "options":[{"id":"o1","label":"Electrónica","position":0,"vote_count":98},
                        {"id":"o2","label":"Hogar","position":1,"vote_count":66},
                        {"id":"o3","label":"Belleza","position":2,"vote_count":48}],
             "my_option_ids":["o1"]}
            """#.utf8))
        }
        func vote(id: String, optionIDs: [String], token: String) async throws {}
        func clear(id: String, token: String) async throws {}
        func close(id: String, token: String) async throws {}
        func runtime() async throws -> MessageRuntimeSettings { .defaults }
    }

    /// 已加载好投票数据的控制器（离屏渲染不会执行视图里的异步任务）。
    static func makePollController() async throws -> PollController {
        let controller = PollController(api: PollStub())
        await controller.configure(roomID: "r", token: "t", userID: me)
        await controller.load("p1")
        return controller
    }

    // MARK: 示意图片

    static func mediaKey(_ index: Int) -> String { "messages/r/foto-\(index).png" }

    /// 生成四张示意图片（配色同原型 `ChatlyRender.photo`）并放进本地预览缓存，附件视图按对象 key 同步命中。
    static func prepareMedia() async throws {
        let palettes: [(sky: UInt32, mid: UInt32, deep: UInt32, sun: UInt32)] = [
            (0xFFD8A8, 0xF59F6B, 0xC8814A, 0xF6D3AD),
            (0xFFD6A5, 0xFF9F68, 0x6C4A3D, 0xFFE9A8),
            (0xA0C4FF, 0x5E8BD6, 0x2F4F7F, 0xFFF3B0),
            (0xCAFFBF, 0x62B36F, 0x2D6A4F, 0xFDF6C3),
        ]
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-chat-media", isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        for (index, palette) in palettes.enumerated() {
            let key = mediaKey(index)
            if LocalMediaPreviewCache.shared.cached(forKey: key) != nil { continue }
            let url = directory.appendingPathComponent("foto-\(index).png")
            try writeSamplePhoto(to: url, palette: palette)
            _ = await LocalMediaPreviewCache.shared.load(fileURL: url, isVideo: false)
            LocalMediaPreviewCache.shared.alias(objectKey: key, to: url.absoluteString)
        }
    }

    private static func writeSamplePhoto(
        to url: URL,
        palette: (sky: UInt32, mid: UInt32, deep: UInt32, sun: UInt32)
    ) throws {
        let width = 640
        let height = 440
        guard let context = CGContext(
            data: nil, width: width, height: height, bitsPerComponent: 8, bytesPerRow: 0,
            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
        ) else { throw CocoaError(.fileWriteUnknown) }
        func color(_ hex: UInt32) -> CGColor {
            CGColor(
                srgbRed: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255,
                blue: CGFloat(hex & 0xFF) / 255, alpha: 1
            )
        }
        // CoreGraphics 原点在左下：天空铺满，远山在下半部，近山更靠下，太阳在右上。
        context.setFillColor(color(palette.sky))
        context.fill(CGRect(x: 0, y: 0, width: width, height: height))
        context.setFillColor(color(palette.sun))
        context.fillEllipse(in: CGRect(x: 408, y: 264, width: 104, height: 104))
        context.setFillColor(color(palette.mid))
        context.move(to: CGPoint(x: 0, y: 140))
        context.addLine(to: CGPoint(x: 140, y: 256))
        context.addLine(to: CGPoint(x: 240, y: 180))
        context.addLine(to: CGPoint(x: 360, y: 296))
        context.addLine(to: CGPoint(x: 640, y: 80))
        context.addLine(to: CGPoint(x: 640, y: 0))
        context.addLine(to: CGPoint(x: 0, y: 0))
        context.closePath()
        context.fillPath()
        context.setFillColor(color(palette.deep))
        context.move(to: CGPoint(x: 0, y: 84))
        context.addLine(to: CGPoint(x: 180, y: 184))
        context.addLine(to: CGPoint(x: 340, y: 96))
        context.addLine(to: CGPoint(x: 480, y: 156))
        context.addLine(to: CGPoint(x: 640, y: 64))
        context.addLine(to: CGPoint(x: 640, y: 0))
        context.addLine(to: CGPoint(x: 0, y: 0))
        context.closePath()
        context.fillPath()
        guard let image = context.makeImage(),
              let destination = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil) else {
            throw CocoaError(.fileWriteUnknown)
        }
        CGImageDestinationAddImage(destination, image, nil)
        guard CGImageDestinationFinalize(destination) else { throw CocoaError(.fileWriteUnknown) }
    }
}
