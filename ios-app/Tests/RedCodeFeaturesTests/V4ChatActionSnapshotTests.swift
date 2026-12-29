import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 聊天第二部分 2a 快照（011 T027，不启动 Simulator）：长按菜单、多选、转发页、置顶条与置顶列表、
/// 会话内搜索、已读详情、媒体预览，在 macOS 宿主上用 `ImageRenderer` 渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染与尺寸；
/// - `V4_CHAT_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照
///   （原型图由 docs/reviews/assets/2026-11-20-v4-chat-ios-2a/capture-prototype.mjs 生成）。
///
/// 画的是真实部件与真实逻辑：菜单条目来自 `V4MessageMenuBuilder`，已读堆叠 `V4ReadStackModel`，
/// 多选底栏 `V4MessageSelection.actions`，置顶条 `V4PinnedCarousel`，搜索 `V4ChatSearchState` 与高亮，
/// 转发页 `V4ForwardView` + `MessageForwardController`，已读详情 `V4MessageReadsPage` + `MessageReadsController`，
/// 预览外框 `V4MediaPreviewChrome`。离屏渲染画不了系统列表、背景模糊与平台输入框（输入框画静态文字）。
@MainActor
final class V4ChatActionSnapshotTests: XCTestCase {
    enum Scene: String, CaseIterable {
        case menuGroup = "chat-menu-group"
        case menuPrivate = "chat-menu-private"
        case select = "chat-select"
        case forward
        case pinned = "chat-pinned"
        case pins = "chat-pins"
        case search = "chat-search"
        case reads
        case media
    }

    static let size = CGSize(width: 390, height: 844)

    override func setUp() async throws {
        RedCodeL10n.override = nil
        try await V4ChatSnapshotData.prepareMedia()
    }

    func testRenderActionSnapshots() async throws {
        let directory = V4ChatSnapshotTests.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let fixtures = try await V4ActionFixtures.make()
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

    /// 菜单浮层把背后的聊天压暗；多选模式底部换成多选底栏。
    func testMenuDimsChatAndSelectionReplacesComposer() async throws {
        let fixtures = try await V4ActionFixtures.make()
        let theme = V4Theme(isDark: false)
        let menu = try V4TestPixels(XCTUnwrap(Self.cgImage(.menuGroup, theme: theme, fixtures: fixtures, scale: 1)))
        let plain = try V4TestPixels(XCTUnwrap(Self.cgImage(.pinned, theme: theme, fixtures: fixtures, scale: 1)))
        XCTAssertLessThan(menu.luminance(x: 20, y: 140), plain.luminance(x: 20, y: 140) - 0.1, "菜单背后变暗")
        let select = try V4TestPixels(XCTUnwrap(Self.cgImage(.select, theme: theme, fixtures: fixtures, scale: 1)))
        XCTAssertGreaterThan(select.differingPixels(from: plain, in: CGRect(x: 0, y: 770, width: 390, height: 60)), 300)
    }

    static func cgImage(
        _ scene: Scene,
        theme: V4Theme,
        fixtures: V4ActionFixtures,
        scale: CGFloat = V4ChatSnapshotTests.scale
    ) -> CGImage? {
        let view = V4ActionScene(scene: scene, fixtures: fixtures)
            .frame(width: size.width, height: size.height)
            .background(theme.colors.bg)
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.v4ChatContentWidth, size.width)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

// MARK: - 数据

@MainActor
struct V4ActionFixtures {
    let polls: PollController
    let auth: AuthController
    let forward: MessageForwardController
    let groupReads: MessageReadsController
    let privateReads: MessageReadsController
    let readers: [MessageReadInfo]

    static let me = V4ChatSnapshotData.me

    static func make() async throws -> V4ActionFixtures {
        let polls = try await V4ChatSnapshotData.makePollController()
        let auth = AuthController.simulatorDevelopment()
        let readers = [
            ("ana", "Ana López", 16, 12), ("beto", "beto", 16, 13), ("admin", "67 Administración", 16, 13),
            ("sofia", "Sofía Hernández", 16, 14), ("alvaro", "Alvaro", 16, 15), ("lupita", "Lupita", 16, 16),
            ("marco", "Marco", 16, 17),
        ].map { id, name, hour, minute in
            MessageReadInfo(userID: id, username: "52155\(id.count)000\(minute)", nickname: name, readAt: V4ChatSnapshotData.at(18, hour, minute))
        }
        let members = [RoomMember(userID: me, username: "me", nickname: "Lucía Gómez")]
            + readers.map { RoomMember(userID: $0.userID, username: $0.username, nickname: $0.nickname) }
            + [RoomMember(userID: "diana", username: "", nickname: "Diana R."), RoomMember(userID: "oscar", username: "5215599990000", nickname: "Óscar")]
        let api = SnapshotActionsAPI(reads: readers)
        let groupReads = MessageReadsController(
            api: api, loadMembers: { _, _ in members }, roomID: "r", messageID: "g-poll", senderID: me
        )
        await groupReads.refresh(token: "t")
        let privateMembers = [RoomMember(userID: me, username: "me"), RoomMember(userID: "ana", username: "ana", nickname: "Ana López")]
        let privateReads = MessageReadsController(
            api: SnapshotActionsAPI(reads: [MessageReadInfo(userID: "ana", username: "ana", nickname: "Ana López", readAt: V4ChatSnapshotData.at(20, 15, 35))]),
            loadMembers: { _, _ in privateMembers },
            roomID: "r", messageID: "p-check", senderID: me
        )
        await privateReads.refresh(token: "t")
        let forward = MessageForwardController(
            api: api,
            sourceRoomID: "g67",
            messageIDs: ["g-thanks"],
            messagePreview: "Gracias por la información",
            chats: V4ChatSnapshotData.chats,
            sendNote: { _, _, _ in nil }
        )
        forward.toggleTarget("u-ana")
        forward.toggleTarget("g-ops")
        return V4ActionFixtures(
            polls: polls, auth: auth, forward: forward, groupReads: groupReads, privateReads: privateReads, readers: readers
        )
    }
}

private actor SnapshotActionsAPI: ChatActionsAPIService {
    let reads: [MessageReadInfo]
    init(reads: [MessageReadInfo]) { self.reads = reads }

    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { reads }
    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }
}

// MARK: - 场景

struct V4ActionScene: View {
    let scene: V4ChatActionSnapshotTests.Scene
    let fixtures: V4ActionFixtures

    @Environment(\.v4Theme) private var theme
    private let data = V4ChatSnapshotData.self
    private var me: String { data.me }

    var body: some View {
        switch scene {
        case .menuGroup: menu(group: true)
        case .menuPrivate: menu(group: false)
        case .select: selection
        case .forward: forward
        case .pinned: chat(group: true, pinned: true)
        case .pins: pins
        case .search: search
        case .reads: reads
        case .media: media
        }
    }

    // MARK: 聊天页骨架

    private var pinnedMessages: [ChatMessage] {
        // 控制器顺序：最近置顶在前（原型 g67 置顶 3 条）。
        data.groupMessages.filter { ["g-admin2", "g-poll", "g-admin1"].contains($0.id) }
            .sorted { $0.timestamp > $1.timestamp }
    }

    private func chat<Top: View, Bottom: View>(
        group: Bool,
        pinned: Bool,
        selection: V4MessageSelection? = nil,
        search: V4ChatSearchState? = nil,
        @ViewBuilder top: () -> Top,
        @ViewBuilder bottom: () -> Bottom
    ) -> some View {
        let messages = group ? data.groupMessages : data.privateMessages
        let items = V4ChatTimeline.build(
            messages: messages, currentUserID: me, isGroup: group, unreadAnchorID: nil,
            pollsAvailable: true, calendar: data.calendar
        ) { _ in group ? "18 nov" : RedCodeL10n.string("chat_today") }
        return VStack(spacing: 0) {
            theme.colors.bg.frame(height: V4ChatSnapshotScene.statusBarHeight)
            top()
            if pinned {
                let carousel = V4PinnedCarousel()
                let list = pinnedMessages
                V4PinnedBar(
                    title: carousel.title(count: list.count),
                    preview: ChatPinnedPresentation.previewLine(list[0]),
                    segmentCount: carousel.segmentCount(count: list.count),
                    activeSegment: carousel.activeSegment(count: list.count),
                    isMultiple: list.count > 1,
                    isJumping: false,
                    onTap: {},
                    onList: {}
                )
            }
            VStack(spacing: 0) {
                ForEach(items) { item in
                    switch item {
                    case .day(_, let label):
                        V4ChatPill(text: label).padding(.horizontal, V4BubbleMetrics.listPadding)
                    case .unreadSeparator:
                        V4UnreadSeparator()
                    case .message(let message, let layout):
                        row(message, layout: layout, group: group, selection: selection, search: search)
                            .padding(.horizontal, V4BubbleMetrics.listPadding)
                            .padding(.vertical, 1)
                    }
                }
            }
            .environment(\.v4SearchHighlight, search?.searchedQuery)
            .padding(.bottom, 6)
            .frame(maxWidth: .infinity, minHeight: 0, maxHeight: .infinity, alignment: .bottom)
            .clipped()
            bottom()
        }
        .background(V4ChatWallpaper())
    }

    private func chat(group: Bool, pinned: Bool) -> some View {
        chat(group: group, pinned: pinned) { header(group: group) } bottom: { composer }
    }

    @ViewBuilder
    private func row(
        _ message: ChatMessage, layout: V4MessageLayout, group: Bool,
        selection: V4MessageSelection?, search: V4ChatSearchState?
    ) -> some View {
        let content = bubble(message, layout: layout, group: group, isSearchCurrent: search?.currentID == message.id)
        if let selection {
            HStack(alignment: .bottom, spacing: 10) {
                V4SelectionCircle(isOn: selection.contains(message.id))
                    .opacity(V4MessageSelection.isSelectable(message) ? 1 : 0)
                    .padding(.bottom, 6)
                content.brightness(selection.contains(message.id) ? -0.04 : 0)
            }
        } else {
            content
        }
    }

    private func header(group: Bool) -> some View {
        V4TopBar(style: .bordered, leading: {
            V4BarButton(.back(count: group ? 2 : 3)) {}
        }, center: {
            V4ChatHeaderTitle(title: group ? "Grupo Oficial de 67 Mall" : "Ana López", isMuted: group) {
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

    private var composer: some View {
        HStack(alignment: .bottom, spacing: 8) {
            V4ComposerRoundButton(icon: "clip", label: "", identifier: "composer-more") {}
            V4ComposerCapsule(onEmoji: {}) { V4ComposerStaticInput(text: "") }
            V4ComposerRoundButton(icon: "mic", label: "", identifier: "composer-voice") {}
        }
        .padding(.horizontal, 10)
        .padding(.top, 6)
        .padding(.bottom, 26)
    }

    private func bubble(_ message: ChatMessage, layout: V4MessageLayout?, group: Bool, isSearchCurrent: Bool = false) -> MessageBubble {
        MessageBubble(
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
            translation: data.translations[message.id],
            senderDisplayName: data.senderNames[message.senderID],
            quoteSenderName: { data.senderNames[$0.senderID] ?? $0.senderName },
            layout: layout,
            senderRoleLabel: (layout?.showsSenderName ?? false) && message.senderID == "admin" ? RedCodeL10n.string("v4_chat_role_admin") : nil,
            currentUserName: "Lucía Gómez",
            forwardText: message.forwardSource.map { V4ForwardLabel.text(for: $0, remarks: [:], profileAdminOnly: false) },
            isSearchCurrent: isSearchCurrent
        )
    }

    // MARK: 菜单

    private func menu(group: Bool) -> some View {
        let message = group
            ? data.groupMessages.first { $0.id == "g-poll" }!
            : data.privateMessages.first { $0.id == "p-card" }!
        let context = V4MessageMenuContext(
            message: message,
            currentUserID: me,
            roomType: group ? .group : .privateChat,
            canCopy: !message.content.isEmpty && message.pollID == nil,
            canForward: message.pollID == nil,
            canFavorite: true,
            canTranslate: !group,
            canPin: true,
            canEdit: false,
            canRecallOthers: false
        )
        let stack = V4ReadStackModel(readers: fixtures.readers, total: 236)
        let entries = V4MessageMenuBuilder.items(context).map { item in
            item == .reads
                ? V4MessageMenuEntry(item: item, title: stack.label, readStack: stack) {}
                : V4MessageMenuEntry(item: item) {}
        }
        return chat(group: group, pinned: group)
            .overlay {
                V4MessageMenuOverlay(
                    isOutgoing: message.senderID == me,
                    reactions: MessageActionSheet.reactionKeys,
                    entries: entries,
                    onReaction: { _ in },
                    onDismiss: {}
                ) {
                    bubble(message, layout: nil, group: group)
                }
            }
    }

    // MARK: 多选

    private var selection: some View {
        let selection = V4MessageSelection(["g-thanks", "g-sofia"])
        let picked = selection.selected(in: data.groupMessages)
        let actions = V4MessageSelection.actions(
            for: picked, currentUserID: me, canForward: { $0.pollID == nil }, copyText: { $0.content.isEmpty ? nil : $0.content }
        )
        return chat(group: true, pinned: true, selection: selection) {
            V4TopBar(
                RedCodeL10n.format("v4_chat_selected_messages", selection.count),
                style: .bordered,
                leading: { V4BarButton(.text(RedCodeL10n.string("chat_cancel"))) {} },
                trailing: { EmptyView() }
            )
        } bottom: {
            V4SelectionBar(actions: actions, onForward: {}, onCopy: {}, onDelete: {})
                .padding(.bottom, 16)
        }
    }

    // MARK: 转发

    private var forward: some View {
        VStack(spacing: 0) {
            theme.colors.bg.frame(height: V4ChatSnapshotScene.statusBarHeight)
            V4ForwardView(
                authController: fixtures.auth,
                controller: fixtures.forward,
                context: .empty,
                onClose: {},
                onDone: { _ in }
            )
        }
    }

    // MARK: 置顶列表

    private var pins: some View {
        chat(group: true, pinned: true)
            .overlay {
                ZStack(alignment: .bottom) {
                    theme.colors.overlay
                    V4PinnedListSheet(
                        messages: pinnedMessages,
                        canUnpin: true,
                        onSelect: { _ in },
                        onUnpin: { _ in },
                        onUnpinAll: {},
                        onClose: {}
                    ) { message in
                        bubble(message, layout: nil, group: true)
                    }
                    .frame(height: 560)
                    .clipShape(RoundedRectangle(cornerRadius: 14, style: .continuous))
                }
            }
    }

    // MARK: 搜索

    private var search: some View {
        var state = V4ChatSearchState()
        state.query = "pedido"
        let hits = data.privateMessages
            .filter { !V4SearchHighlighter.ranges(of: "pedido", in: $0.content).isEmpty }
            .sorted { $0.timestamp > $1.timestamp }
            .map(\.id)
        state.apply(results: hits, for: "pedido")
        return chat(group: false, pinned: false, search: state) {
            V4ChatSearchTopBar(query: .constant(state.query), onSubmit: {}, onCancel: {})
        } bottom: {
            V4ChatSearchDock(state: state, onOlder: {}, onNewer: {})
                .padding(.bottom, 16)
        }
    }

    // MARK: 已读详情

    private var reads: some View {
        let message = data.groupMessages.first { $0.id == "g-poll" }!
        return VStack(spacing: 0) {
            theme.surfaces.grouped.frame(height: V4ChatSnapshotScene.statusBarHeight)
            V4MessageReadsPage(
                authController: fixtures.auth,
                controller: fixtures.groupReads,
                message: message,
                isGroup: true,
                remarks: ["ana": "VIP · CDMX"],
                context: .empty,
                onClose: {}
            ) {
                bubble(message, layout: nil, group: true)
            }
        }
    }

    // MARK: 预览

    private var media: some View {
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("v4-ios-chat-media", isDirectory: true)
            .appendingPathComponent("foto-1.png")
        return ZStack {
            Color.black
            if let image = platformImage(from: url) {
                image.resizable().scaledToFit()
            }
            V4MediaPreviewChrome(
                senderName: "Ana López",
                dateText: "2026/11/20 15:40",
                counter: "2/4",
                pageCount: 4,
                currentIndex: 1,
                onClose: {},
                onMore: {},
                onForward: {},
                onSave: {},
                onLocate: {}
            )
            .padding(.top, V4ChatSnapshotScene.statusBarHeight)
        }
    }
}
