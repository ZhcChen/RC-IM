import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 设置与我的快照（011 T030，不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把各页渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_SETTINGS_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照，
///   原型图由 docs/reviews/assets/2026-11-20-v4-settings-ios/capture-prototype.mjs 生成。
///
/// 画的是真实的页面部件（`V4MinePage`、`V4SettingsRootContent`、`V4PrivacyContent`、`V4NotificationsContent`、
/// `V4AppearanceContent`、`V4DataStorageContent`、`V4FoldersContent`、`V4FolderEditorContent`、`V4LanguageContent`），
/// 入口列表来自真实的可见性规则（`V4SettingsEntry.visibleSections`）；离屏渲染画不了 ScrollView 与输入框，改为静态堆叠。
@MainActor
final class V4SettingsSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SETTINGS_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-settings", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderSettingsSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered: [String] = []
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4SettingsScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme), "\(scene.rawValue) 渲染失败")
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
        XCTAssertEqual(rendered.count, V4ChatSnapshotTests.variants.count * V4SettingsScene.Scene.allCases.count)
    }

    /// 西语固定版没有语言入口：设置首页第二组少一行，下方内容整体上移。
    func testSpanishEditionRootHasNoLanguageRow() throws {
        let theme = V4Theme(isDark: false)
        let normal = try V4TestPixels(XCTUnwrap(Self.cgImage(.settings, theme: theme, scale: 1)))
        let spanish = try V4TestPixels(XCTUnwrap(Self.cgImage(.settingsSpanish, theme: theme, scale: 1)))
        XCTAssertGreaterThan(normal.differingPixels(from: spanish, in: CGRect(x: 0, y: 380, width: 390, height: 300)), 500)
        XCTAssertEqual(normal.differingPixels(from: spanish, in: CGRect(x: 0, y: 0, width: 390, height: 300)), 0, "上方入口一致")
    }

    /// 外观：主色与字号变化体现在主题卡片 / 预览气泡上；深色主题整体变暗。
    func testAppearanceFollowsSelections() throws {
        let light = try V4TestPixels(XCTUnwrap(Self.cgImage(.appearance, theme: V4Theme(isDark: false), scale: 1)))
        let custom = try V4TestPixels(XCTUnwrap(Self.cgImage(.appearanceCustom, theme: V4Theme(isDark: false), scale: 1)))
        XCTAssertGreaterThan(light.differingPixels(from: custom, in: CGRect(x: 0, y: 100, width: 390, height: 700)), 2_000)
        let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(.appearance, theme: V4Theme(isDark: true), scale: 1)))
        XCTAssertGreaterThan(light.luminance(x: 8, y: 300), 0.85)
        XCTAssertLessThan(dark.luminance(x: 8, y: 300), 0.1)
    }

    /// v3 服务端（服务端设置不可用）：隐私页只剩“正在输入”与安全入口，与 v4 服务端版式不同。
    func testPrivacyWithoutServerSettingsHidesServerRows() throws {
        let theme = V4Theme(isDark: false)
        let full = try V4TestPixels(XCTUnwrap(Self.cgImage(.privacy, theme: theme, scale: 1)))
        let legacy = try V4TestPixels(XCTUnwrap(Self.cgImage(.privacyLegacy, theme: theme, scale: 1)))
        XCTAssertGreaterThan(full.differingPixels(from: legacy, in: CGRect(x: 0, y: 100, width: 390, height: 300)), 1_000)
    }

    static func cgImage(_ scene: V4SettingsScene.Scene, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4SettingsScene(scene: scene)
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

struct V4SettingsScene: View {
    enum Scene: String, CaseIterable {
        case mine
        case settings
        case settingsSpanish = "settings-es"
        case privacy
        case privacyLastSeen = "privacy-lastseen"
        case privacyLegacy = "privacy-v3"
        case notifications
        case appearance
        case appearanceLower = "appearance-lower"
        case appearanceCustom = "appearance-custom"
        case data
        case folders
        case foldersFull = "folders-full"
        case folderNew = "folder-new"
        case folderEdit = "folder-edit"
        case language
        case languageSystem = "language-system"
    }

    let scene: Scene

    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            theme.surfaces.grouped.frame(height: V4ContactsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4SettingsSnapshotTests.size.width, height: V4SettingsSnapshotTests.size.height)
        .background(theme.surfaces.grouped)
    }

    private func tabRoot<Content: View>(_ tab: AppTab, @ViewBuilder content: () -> Content) -> some View {
        V4ShellFrame(
            selection: .constant(tab),
            badgeCounts: [.chats: 3, .contacts: 2],
            selfAvatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 24),
            plusMenuPresented: .constant(false),
            plusMenuEntries: V4PlusMenuEntry.allCases,
            onPlusMenuEntry: { _ in }
        ) {
            // 固定高度 + 顶对齐：内容超出时从顶部开始、底部被裁掉（像真实 ScrollView）。
            // 用 maxHeight: .infinity 的话，超高内容会撑大 V4ShellFrame 的 ZStack，被整体居中而上移。
            VStack(spacing: 0) { content() }
                .frame(
                    width: V4SettingsSnapshotTests.size.width,
                    height: V4SettingsSnapshotTests.size.height - V4ContactsSnapshotTests.statusBarHeight,
                    alignment: .top
                )
                .background(theme.surfaces.grouped)
        }
        .clipped()
    }

    private func subpage<Trailing: View, Content: View>(
        _ title: String,
        @ViewBuilder trailing: @escaping () -> Trailing,
        @ViewBuilder content: @escaping () -> Content
    ) -> some View {
        V4ContactsSubpage(title: RedCodeL10n.string(title), onBack: {}, trailing: trailing, content: content)
    }

    private func subpage<Content: View>(_ title: String, @ViewBuilder content: @escaping () -> Content) -> some View {
        subpage(title, trailing: { EmptyView() }, content: content)
    }

    private static let settings = UserSettings(
        lastSeenVisibility: .contacts, phoneVisibility: .contacts, friendRequestPolicy: .everyone,
        discoverableByPhone: true, readReceiptsEnabled: true, notifyPrivate: true, notifyGroup: true,
        notifyShowPreview: true, linkPreviewEnabled: true, updatedAt: Date(timeIntervalSince1970: 1_800_000_000)
    )

    private static let folders: [ChatFolder] = [
        ChatFolder(id: "f-work", name: "Trabajo", emoji: "💼", includeTypes: [.groups], excludeFlags: [.muted], position: 0),
        ChatFolder(id: "f-vip", name: "VIP", includeRoomIDs: ["r1", "r2", "r3"], position: 1),
        ChatFolder(id: "f-clients", name: "Clientes", includeTypes: [.customers], excludeFlags: [.archived], position: 2),
    ]

    private static let chats: [String: V4FolderEditorContent.ChatItem] = [
        "r1": .init(id: "r1", title: "Ana López · VIP", isGroup: false),
        "r2": .init(id: "r2", title: "Mayoreo Centro 67", isGroup: true),
        "r3": .init(id: "r3", title: "Miguel Ángel", isGroup: false),
    ]

    private func rootSections(_ edition: AppEdition) -> [[V4SettingsEntry]] {
        V4SettingsEntry.visibleSections(edition: edition, foldersSupport: .supported, hasFavorites: true, hasNetworkDiagnostics: true)
    }

    private var rootValues: [V4SettingsEntry: String] {
        [.appearance: RedCodeL10n.string(V4ThemeMode.light.titleKey), .language: RedCodeL10n.effectiveLanguage.nativeName, .folders: "3", .about: "4.0.0"]
    }

    @ViewBuilder
    private var content: some View {
        switch scene {
        case .mine:
            tabRoot(.mine) {
                V4MinePage.topBar(entries: Set(V4MineEntry.allCases)) { _ in }
                V4MinePage(
                    name: "Lucía Gómez",
                    username: "525512345678",
                    avatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 96),
                    phone: V4MineInfo.phone(for: AuthUser(id: "me", username: "525512345678")),
                    onCopy: { _ in },
                    onSelect: { _ in }
                )
            }
        case .settings, .settingsSpanish:
            tabRoot(.settings) {
                V4TopBar(RedCodeL10n.string("settings"), style: .grouped, leading: { EmptyView() }, trailing: { EmptyView() })
                V4SettingsRootContent(
                    sections: rootSections(scene == .settings ? .normal : .spanishFixed),
                    values: rootValues,
                    onSelect: { _ in },
                    onLogout: {}
                )
            }
        case .privacy, .privacyLegacy:
            subpage("v4_settings_privacy") {
                V4PrivacyContent(
                    settings: scene == .privacy ? Self.settings : nil,
                    isLoading: false,
                    typingStatus: true,
                    actions: .init()
                )
            }
        case .privacyLastSeen:
            subpage("v4_settings_privacy") {
                V4PrivacyContent(settings: Self.settings, isLoading: false, typingStatus: true, actions: .init())
            }
            .overlay {
                ZStack(alignment: .bottom) {
                    theme.colors.overlay
                    V4ActionSheetPanel(
                        title: RedCodeL10n.string("v4_privacy_last_seen_title"),
                        actions: UserSettings.Visibility.allCases.map { option in
                            V4SheetAction(option.title, icon: option == .contacts ? "check" : nil) {}
                        },
                        cancelTitle: RedCodeL10n.string("cancel"),
                        dismiss: {}
                    )
                }
            }
        case .notifications:
            subpage("v4_settings_notifications") {
                V4NotificationsContent(
                    settings: Self.settings,
                    isLoading: false,
                    local: NotificationPreferences(),
                    systemAllowed: true,
                    systemActionTitle: RedCodeL10n.string("enabled"),
                    isResetting: false,
                    actions: .init()
                )
            }
        case .appearance:
            subpage("v4_settings_appearance") { appearance(custom: false) }
        case .appearanceCustom:
            // 选了樱粉 + 最大字号 + 薄荷背景：整页（含开关、勾选、预览气泡）跟随主色与字号。
            subpage("v4_settings_appearance") { appearance(custom: true) }
                .v4Theme(V4Theme(isDark: theme.isDark, accentID: "pink", fontScale: .extraLarge))
        case .appearanceLower:
            subpage("v4_settings_appearance") {
                appearance(custom: false).offset(y: -470)
            }
        case .data:
            subpage("v4_settings_data") {
                V4DataStorageContent(
                    cacheText: "2,9 GB",
                    isClearing: false,
                    autoDownload: true,
                    message: nil,
                    actions: .init(networkDiagnostics: {})
                )
            }
        case .folders, .foldersFull:
            subpage("v4_settings_folders", trailing: {
                V4BarButton(.text(RedCodeL10n.string("v4_folders_sort"))) {}
            }) {
                V4FoldersContent(
                    folders: scene == .folders
                        ? Self.folders
                        : (0..<20).map { ChatFolder(id: "f\($0)", name: "Carpeta \($0 + 1)", includeTypes: [.groups], position: $0) },
                    maxFolders: 20,
                    isReordering: false,
                    actions: .init()
                )
                // 满 20 个：滚到列表底部，显示禁用的“新建分组”与上限提示。
                .offset(y: scene == .foldersFull ? -1_000 : 0)
            }
        case .folderNew:
            subpage("v4_folder_new_title", trailing: { V4BarButton(.text(RedCodeL10n.string("save"))) {} }) {
                V4FolderEditorContent(
                    name: .constant(""),
                    emoji: .constant(""),
                    draft: ChatFolderDraft(name: "", excludeFlags: [.archived]),
                    chats: Self.chats,
                    error: V4ChatFolderRules.Issue.nameEmpty.message,
                    actions: .init()
                )
            }
        case .folderEdit:
            subpage("v4_folder_edit_title", trailing: { V4BarButton(.text(RedCodeL10n.string("save"))) {} }) {
                V4FolderEditorContent(
                    name: .constant("Clientes"),
                    emoji: .constant("⭐"),
                    draft: ChatFolderDraft(
                        name: "Clientes", emoji: "⭐", includeTypes: [.privateChats, .customers],
                        includeRoomIDs: ["r1", "r2"], excludeFlags: [.archived]
                    ),
                    chats: Self.chats,
                    error: nil,
                    actions: .init(delete: {})
                )
            }
        case .language, .languageSystem:
            // `.languageSystem`：选中「跟随系统」（未手动选过语言时的默认状态）。
            subpage("language") {
                V4LanguageContent(
                    languages: AppLanguage.selectable,
                    selected: scene == .language ? RedCodeL10n.effectiveLanguage : nil
                ) { _ in }
            }
        }
    }

    private func appearance(custom: Bool) -> some View {
        V4AppearanceContent(
            themeMode: custom ? .system : (theme.isDark ? .dark : .light),
            accentID: custom ? "pink" : theme.accentID,
            fontScale: custom ? .extraLarge : .standard,
            wallpaper: custom ? .mint : .classic,
            bigEmojiAnimation: true,
            linkPreviewDisplay: true,
            sendLinkPreview: true,
            actions: .init()
        )
    }
}
