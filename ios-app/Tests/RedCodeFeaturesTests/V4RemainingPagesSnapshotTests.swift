import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// 011 T031 收尾：剩余 v3 页面换成 v4 外观后的离屏快照（不启动 Simulator）。在 macOS 宿主上用 `ImageRenderer`
/// 渲染真实的显示部件，浅 / 深色各一张。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸与几个关键像素；
/// - `V4_REMAINING_SNAPSHOT_DIR=<目录>` 时输出 `ios-<场景>-<light|dark>.png`，与原型截图并排对照。
@MainActor
final class V4RemainingPagesSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_REMAINING_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-remaining", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderRemainingPageSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered = 0
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4RemainingScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), Self.size.width * V4ChatSnapshotTests.scale)
                XCTAssertEqual(CGFloat(image.height), Self.size.height * V4ChatSnapshotTests.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered += 1
            }
        }
        XCTAssertEqual(rendered, V4ChatSnapshotTests.variants.count * V4RemainingScene.Scene.allCases.count)
    }

    /// 每个页面都有深色配色：深色主题下页面底（左下角）为深色，浅色主题下为浅色——不再有“外壳深、正文浅”的 v3 页面。
    func testEveryPageHasDarkPalette() throws {
        // 头像确认弹窗场景带半透明遮罩，底色不作判断。
        for scene in V4RemainingScene.Scene.allCases where scene != .profileAvatar {
            let light = try V4TestPixels(XCTUnwrap(Self.cgImage(scene, theme: V4Theme(isDark: false), scale: 1)))
            let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(scene, theme: V4Theme(isDark: true), scale: 1)))
            XCTAssertGreaterThan(light.luminance(x: 4, y: 830), 0.85, "\(scene.rawValue) 浅色底")
            XCTAssertLessThan(dark.luminance(x: 4, y: 830), 0.15, "\(scene.rawValue) 深色底")
            XCTAssertLessThan(dark.luminance(x: 4, y: 20), 0.15, "\(scene.rawValue) 深色顶栏")
        }
    }

    /// 状态不同、版式不同：扫码登录待确认 vs 已确认；诊断未检测 vs 失败；举报表单 vs 已提交。
    func testStatesDiffer() throws {
        let theme = V4Theme(isDark: false)
        let area = CGRect(x: 0, y: 80, width: 390, height: 500)
        func pixels(_ scene: V4RemainingScene.Scene) throws -> V4TestPixels {
            try V4TestPixels(XCTUnwrap(Self.cgImage(scene, theme: theme, scale: 1)))
        }
        XCTAssertGreaterThan(try pixels(.qrLogin).differingPixels(from: try pixels(.qrLoginConfirmed), in: area), 1_000)
        XCTAssertGreaterThan(try pixels(.netdiag).differingPixels(from: try pixels(.netdiagFailed), in: area), 500)
        XCTAssertGreaterThan(try pixels(.report).differingPixels(from: try pixels(.reportDone), in: area), 1_000)
        XCTAssertGreaterThan(try pixels(.favorites).differingPixels(from: try pixels(.favoritesEmpty), in: area), 1_000)
    }

    func testFavoriteIconsExist() {
        for type in ["file", "link", "image", "audio", "video", "contact", "contact_card", "text", "other"] {
            XCTAssertNotNil(V4IconPaths.all[V4FavoriteItem.icon(for: type)], type)
        }
    }

    static func cgImage(_ scene: V4RemainingScene.Scene, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4RemainingScene(scene: scene)
            .frame(width: size.width, height: size.height)
            .v4Theme(theme)
            .environment(\.v4IconProvider, V4ComponentSnapshotTests.noAssetFallback)
            .environment(\.v4StaticRendering, true)
            .environment(\.locale, Locale(identifier: "es"))
        let renderer = ImageRenderer(content: view)
        renderer.scale = scale
        renderer.isOpaque = true
        return renderer.cgImage
    }
}

// MARK: - 场景

struct V4RemainingScene: View {
    enum Scene: String, CaseIterable {
        case netdiag = "netdiag"
        case netdiagFailed = "netdiag-failed"
        case stickers = "stickers"
        case stickersEmpty = "stickers-empty"
        case stickerStore = "sticker-store"
        case stickerDetail = "sticker-detail"
        case profileEdit = "profile-edit"
        case profileAvatar = "profile-avatar"
        case chatSettings = "chat-settings"
        case chatBackground = "chat-background"
        case chatInfo = "chat-info"
        case language = "login-language"
        case myQR = "my-qr"
        case scanUser = "scan-user"
        case scanUserFriend = "scan-user-friend"
        case qrLogin = "qr-login"
        case qrLoginConfirmed = "qr-login-confirmed"
        case qrLoginExpired = "qr-login-expired"
        case scanGroup = "scan-group"
        case groupName = "group-name"
        case groupDesc = "group-desc"
        case groupJoin = "group-join-id"
        case report = "report"
        case reportDone = "report-done"
        case favorites = "favorites"
        case favoritesEmpty = "favorites-empty"
        case search = "global-search"
        case searchResults = "global-search-results"
        case messageSearch = "message-search"
        case translation = "translation-pair"
        case poll = "poll-create"
        case dissolve = "group-dissolve"
        case memberCard = "group-member-card"
    }

    let scene: Scene

    @Environment(\.v4Theme) private var theme

    static let now = Date(timeIntervalSince1970: 1_795_176_000)

    var body: some View {
        content
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(theme.surfaces.grouped)
    }

    /// 全局搜索分段示例（011 T047）：聊天 1、联系人（好友 + 群成员）2、@用户名 1、消息 1。
    static var globalSearchSample: V4GlobalSearchResults {
        V4GlobalSearchResults.make(
            query: "ana",
            chats: [
                ChatSummary(roomID: "p-ana", displayName: "Ana López", roomType: .privateChat, friendUserID: "u-ana"),
                ChatSummary(roomID: "g-qa", displayName: "Grupo QA", roomType: .group),
            ],
            contacts: [ContactSummary(userID: "u-ana", username: "ana_lopez", nickname: "Ana López")],
            groupMembers: ["g-qa": [RoomMember(userID: "u-anabel", username: "5255", nickname: "Anabel")]],
            directory: [AuthUser(id: "u-ana2", username: "ana.mx", nickname: "Ana MX")],
            messages: [V4SearchResultRow(id: "m1", title: "Grupo QA", colorSeed: "g-qa", time: "11-05 18:02", line: "Laura: Ana llega mañana")],
            messagesHasMore: false,
            isPending: false,
            messageError: nil,
            currentUserID: "me",
            remarks: [:]
        )
    }

    private func page<C: View>(_ titleKey: String, @ViewBuilder trailing: @escaping () -> some View = { EmptyView() }, @ViewBuilder content: @escaping () -> C) -> some View {
        V4ContactsSubpage(title: RedCodeL10n.string(titleKey), onBack: {}, trailing: trailing, content: content)
    }

    private static let packs: [EmojiPack] = [
        EmojiPack(id: "p1", name: "Gatos", description: "Gatitos para todo", items: (1...8).map { EmojiItem(id: "s\($0)", packID: "p1", imageURL: "") }),
        EmojiPack(id: "p2", name: "Ofertas", items: (1...4).map { EmojiItem(id: "o\($0)", packID: "p2", imageURL: "") }),
        EmojiPack(id: "p3", name: "Buen Fin", packType: .suite),
    ]

    @ViewBuilder
    private var content: some View {
        switch scene {
        case .netdiag, .netdiagFailed:
            page("network_diagnostics") {
                V4NetworkDiagnosticsContent(
                    apiAddress: "https://api.imchatly.com",
                    webSocketStatus: scene == .netdiag ? .authenticated : .error,
                    probeState: scene == .netdiag
                        ? .finished(ConnectivityProbeResult(reachable: true, statusCode: 200, failureCategory: nil, durationMs: 126))
                        : .finished(ConnectivityProbeResult(reachable: false, statusCode: nil, failureCategory: "timeout", durationMs: 10_000)),
                    records: [
                        NetworkRequestRecord(time: Self.now, method: "GET", host: "api.imchatly.com", path: "/rooms", statusCode: 200, failureCategory: nil, durationMs: 88),
                        NetworkRequestRecord(time: Self.now, method: "POST", host: "api.imchatly.com", path: "/messages", statusCode: nil,
                                             failureCategory: scene == .netdiag ? nil : "timeout", durationMs: 10_000),
                    ],
                    copied: false,
                    onRecheck: {},
                    onCopy: {}
                )
            }
        case .stickers, .stickersEmpty:
            page("my_stickers", trailing: { V4BarButton(.text(RedCodeL10n.string("sticker_store"))) {} }) {
                V4MyStickersContent(
                    packs: scene == .stickers ? Self.packs : [],
                    isLoading: false, operationMessage: nil, errorMessage: nil, removingIDs: ["p2"],
                    resolve: { _ in nil }, onOpen: { _ in }, onRemove: { _ in }, onBrowse: {}
                )
            }
        case .stickerStore:
            page("sticker_store") {
                V4StickerStoreContent(
                    query: .constant(""),
                    entries: Self.packs.enumerated().map { StickerStoreEntry(pack: $1, isAdded: $0 == 0) },
                    isLoading: false, errorMessage: nil, mutatingIDs: [], resolve: { _ in nil },
                    onOpen: { _ in }, onToggle: { _ in }
                )
            }
        case .stickerDetail:
            page("sticker_pack") {
                V4StickerPackDetailContent(
                    detail: StickerPackDetail(pack: Self.packs[0], items: Self.packs[0].items, isAdded: true),
                    isLoading: false, isMutating: false, errorMessage: nil, resolve: { _ in nil },
                    onToggle: {}, onRetry: {}
                )
            }
        case .profileEdit, .profileAvatar:
            ZStack {
                page("mine_profile_title", trailing: { V4BarButton(.text(RedCodeL10n.string("save"))) {} }) {
                    V4ProfileEditContent(
                        avatar: V4Avatar(name: "Chen Ventas", size: 96),
                        nickname: .constant("Chen Ventas"),
                        account: "525512340000",
                        isBusy: false,
                        errorMessage: nil,
                        savedMessage: scene == .profileEdit ? RedCodeL10n.string("mine_profile_saved") : nil,
                        onChangeAvatar: {}
                    )
                }
                if scene == .profileAvatar {
                    V4CenteredOverlay {
                        V4AvatarConfirmPanel(image: nil, errorMessage: nil, isUploading: false, onCancel: {}, onConfirm: {})
                    }
                }
            }
        case .chatSettings:
            page("chat_settings_title") {
                V4ChatSettingsContent(
                    backgroundLabel: RedCodeL10n.string("follow_current_theme"),
                    autoDownload: .constant(true),
                    cacheLabel: "48 MB",
                    message: nil, errorMessage: nil,
                    onOpen: { _ in }, onClearCache: {}, onClearHistory: {}
                )
            }
        case .chatBackground:
            page("chat_background") {
                V4ChatBackgroundContent(selected: ChatBackgroundPreference(kind: .preset, value: "blue")) { _ in }
            }
        case .chatInfo:
            page("chat_information") {
                V4ChatInfoContent(
                    avatar: V4Avatar(name: "Ana López", size: 96),
                    title: "Ana López",
                    muted: .constant(false), pinned: .constant(true), togglesEnabled: true,
                    showsSearch: true, showsChatSettings: true, canClear: true, errorMessage: nil,
                    onOpen: { _ in }, onClear: {}
                )
            }
        case .language:
            V4SheetPage(title: RedCodeL10n.string("language"), onClose: {}) {
                V4LanguageContent(languages: AppLanguage.selectable, selected: .spanish) { _ in }
            }
        case .myQR:
            page("my_qr_code") {
                V4MyQRCodeContent(
                    avatar: V4Avatar(name: "Chen Ventas", size: 64),
                    name: "Chen Ventas",
                    username: "525512340000",
                    qrImage: QrImageCodec.makeQRCode(payload: "redcode://user/u-1", sizePx: 400).map(V4PlatformImage.from(cgImage:)),
                    onSave: {}, onShare: {}
                )
            }
        case .scanUser, .scanUserFriend:
            page("discover_card_title") {
                V4ScannedUserCardContent(
                    avatar: V4Avatar(name: "Pedro Gómez", size: 88),
                    name: "Pedro Gómez",
                    username: "525533221100",
                    relation: scene == .scanUser ? .none : .friend,
                    isSending: false, canSend: true, errorMessage: nil,
                    onAdd: {}, onRescan: {}
                )
            }
        case .qrLogin, .qrLoginConfirmed, .qrLoginExpired:
            page("confirm_login") {
                V4QrLoginConfirmContent(
                    phase: scene == .qrLogin ? .pending : (scene == .qrLoginConfirmed ? .confirmed : .expired),
                    errorMessage: nil, isSubmitting: false,
                    onConfirm: {}, onReject: {}, onRetry: {}
                )
            }
        case .scanGroup:
            page("discover_scan_group_recognized") { V4ScanGroupPlaceholderContent() }
        case .groupName, .groupDesc:
            V4GroupTextEditContent(
                field: scene == .groupName ? .name : .description,
                text: .constant(scene == .groupName ? "Promos Buen Fin 2026" : "Ofertas y cupones del Buen Fin para clientes frecuentes."),
                avatar: V4Avatar(name: "Promos Buen Fin", size: 72),
                canSave: true, isSaving: false, errorMessage: nil,
                onBack: {}, onSave: {}
            )
        case .groupJoin:
            V4GroupPage(title: RedCodeL10n.string("group_join_title"), onBack: {}, trailing: { EmptyView() }) {
                V4GroupJoinByIDContent(
                    idText: .constant("8842117"),
                    status: V4GroupJoinByIDStatus(
                        roomID: "8842117", name: "Promos Buen Fin",
                        description: "Ofertas y cupones del Buen Fin",
                        presentation: GroupJoinPresentation(status: GroupJoinStatus(
                            room: GroupJoinRoom(id: "8842117", name: "Promos Buen Fin"), isMember: false, joinApprovalRequired: true
                        )),
                        reviewNote: nil
                    ),
                    avatar: { status in V4Avatar(name: status.name, size: 56) },
                    message: .constant(""),
                    errorKey: nil, isLoading: false, isBusy: false, isSubmitting: false,
                    onLookup: {}, onPrimary: { _ in }, onLater: {}
                )
            }
        case .report, .reportDone:
            V4ReportContent(
                title: RedCodeL10n.string("report_group"),
                model: V4ReportModel(
                    targetType: .room, targetTitle: "Promos Buen Fin", targetSubtitle: "128 miembros",
                    reasons: ReportReason.reasons(for: .room), selectedReason: .spam,
                    screenshots: ["screenshot-1.png"], remainingSlots: 3, canSubmit: true,
                    isSuccess: scene == .reportDone
                ),
                detail: .constant(""),
                backLabel: RedCodeL10n.string("contacts_report_back_to_group"),
                actions: .init()
            )
        case .favorites, .favoritesEmpty:
            page("chat_favorites_title") {
                V4FavoritesContent(
                    items: scene == .favorites ? [
                        V4FavoriteItem(id: "m1", title: "Ana López", meta: "Texto · 09:12", preview: "¿Siguen con la promoción del Buen Fin?", icon: "bookmark"),
                        V4FavoriteItem(id: "m2", title: "Promos Buen Fin", meta: "Imagen · Ayer 18:02", preview: "[Imagen]", icon: "image"),
                        V4FavoriteItem(id: "m3", title: "Carlos Ruiz", meta: "Archivo · 11-12 10:40", preview: "catalogo.pdf", icon: "file", isRemoving: true),
                    ] : [],
                    isLoading: false, errorMessage: nil, removalError: nil,
                    onOpen: { _ in }, onRemove: { _ in }, onRetry: {}
                )
            }
        case .search, .searchResults:
            V4GlobalSearchPage(onBack: {}) {
                V4GlobalSearchContent(
                    input: .constant(scene == .search ? "" : "ana"),
                    segment: .constant(scene == .search ? .chats : .people),
                    results: scene == .search ? V4GlobalSearchResults(query: "") : Self.globalSearchSample,
                    keywords: ["cupón", "envío", "precio"]
                )
            }
        case .messageSearch:
            page("chat_search_title") {
                V4MessageSearchContent(
                    query: .constant("cupón"),
                    roomOptions: [.init(id: "", title: RedCodeL10n.string("chat_search_all_rooms"))],
                    selectedRoomID: .constant(""),
                    typeOptions: MessageSearchView.typeOptions,
                    selectedType: .constant(""),
                    isSearching: false, isIndexing: false, errorMessage: nil, totalResults: 1,
                    results: [V4SearchResultRow(id: "r1", title: "Promos Buen Fin", colorSeed: "g1", time: "05/11 18:02", line: "Laura: Cupón válido", detail: "text · local")],
                    hasMore: false, onSearch: {}, onLoadMore: {}
                )
            }
        case .translation:
            V4TranslationPairContent(source: .constant(.es), target: .constant(.en), onConfirm: {}, onCancel: {})
        case .poll:
            V4SheetPage(title: RedCodeL10n.string("poll_create"), onClose: {}) {
                V4CreatePollContent(
                    question: .constant("¿Qué día abrimos?"),
                    options: .constant(["Viernes", "Sábado", ""]),
                    answerMode: .constant(.single),
                    uncertain: false, invalid: false, errorMessage: nil, available: true, creating: false,
                    onSubmit: {}, onBackToChat: {}
                )
            }
        case .dissolve:
            GroupDissolveSheet(roomName: "Promos Buen Fin", onConfirm: {}, onCancel: {})
        case .memberCard:
            GroupMemberContactCard(
                target: GroupContactTarget(member: RoomMember(userID: "u1", username: "525511112222", role: "admin"), name: "Laura Méndez", role: "admin"),
                token: nil, isOpening: false, errorText: nil, onSendMessage: {}
            )
        }
    }
}
