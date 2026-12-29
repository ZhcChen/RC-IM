import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeFeatures

/// v4 导航外壳快照（011 T026，不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把外壳渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确；
/// - `V4_SHELL_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照，
///   原型图由 docs/reviews/assets/2026-11-20-v4-navigation-shell/ios-capture-prototype.mjs 生成。
///
/// 渲染的是外壳的真实组件：`V4ShellFrame`（悬浮底栏 +“+”菜单浮层）、`V4TabRootPage`、聊天页顶栏、“我的”页。
/// 聊天 / 联系人 / 设置三个场景的内容区是示意内容：真实应用里这块是现有 v3 页面，离屏渲染画不了
/// （依赖登录态与系统列表控件），所以用 v4 组件摆出同等密度的列表，只用来看外壳与内容的层叠关系。
@MainActor
final class V4ShellSnapshotTests: XCTestCase {
    static let scale: CGFloat = 2

    static let variants: [(name: String, theme: V4Theme, scenes: [V4ShellSnapshotScene.Scene])] = [
        ("light", V4Theme(isDark: false), V4ShellSnapshotScene.Scene.allCases),
        ("dark", V4Theme(isDark: true), V4ShellSnapshotScene.Scene.allCases),
        // 第二种主色：选中底色、角标、菜单图标、头像描边是主色的主要落点。
        ("light-green", V4Theme(isDark: false, accentID: "green"), [.chats, .chatsPlus, .mine]),
        ("dark-green", V4Theme(isDark: true, accentID: "green"), [.chats, .chatsPlus, .mine]),
    ]

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SHELL_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-shell", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderShellSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered: [String] = []
        for variant in Self.variants {
            for scene in variant.scenes {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), V4ShellSnapshotScene.size.width * Self.scale)
                XCTAssertEqual(CGFloat(image.height), V4ShellSnapshotScene.size.height * Self.scale)
                let name = "ios-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered.append(name)
            }
        }
        XCTAssertEqual(rendered.count, 16)
        XCTAssertEqual(Set(rendered).count, rendered.count)
    }

    /// 选中 Tab 的主色浅底只出现在当前 Tab 上，切换 Tab 后跟着移动。
    func testSelectedTabHighlightFollowsSelection() throws {
        let theme = V4Theme(isDark: false)
        let chats = try V4TestPixels(XCTUnwrap(Self.cgImage(.chats, theme: theme, scale: 1)))
        let mine = try V4TestPixels(XCTUnwrap(Self.cgImage(.mine, theme: theme, scale: 1)))
        // 底栏内四等分（左右各 21 + 内边距 4），取每格左侧、图标与文字之外的一点。
        let barTop = Int(V4ShellSnapshotScene.size.height) - 21 - 56
        let cell = (390.0 - 42 - 8) / 4
        func sample(_ pixels: V4TestPixels, tab index: Int) -> (r: Double, g: Double, b: Double, a: Double) {
            pixels.rgba(x: Int(21 + 4 + cell * Double(index) + 12), y: barTop + 28)
        }
        func isTinted(_ color: (r: Double, g: Double, b: Double, a: Double)) -> Bool {
            // 主色浅底偏蓝：蓝通道明显高于红通道。
            color.b - color.r > 0.04
        }
        XCTAssertTrue(isTinted(sample(chats, tab: 0)))
        XCTAssertFalse(isTinted(sample(chats, tab: 3)))
        XCTAssertTrue(isTinted(sample(mine, tab: 3)))
        XCTAssertFalse(isTinted(sample(mine, tab: 0)))
    }

    /// “+”菜单浮层盖住整个外壳（含底栏），菜单在右上角。
    func testPlusMenuLayerCoversShellAndSitsTopTrailing() throws {
        let theme = V4Theme(isDark: false)
        let closed = try V4TestPixels(XCTUnwrap(Self.cgImage(.chats, theme: theme, scale: 1)))
        let open = try V4TestPixels(XCTUnwrap(Self.cgImage(.chatsPlus, theme: theme, scale: 1)))
        let top = 50 + Int(V4ShellMetrics.plusMenuTop)
        let menu = CGRect(x: 390 - 12 - 200, y: CGFloat(top), width: 200, height: 4 * 46 + 12)
        // 菜单面板内部近白（玻璃底），左侧同一高度的列表被遮罩压暗。
        XCTAssertGreaterThan(open.luminance(x: Int(menu.midX) + 60, y: top + 30), 0.9)
        XCTAssertLessThan(open.luminance(x: 20, y: top + 30), closed.luminance(x: 20, y: top + 30) - 0.05)
        // 底栏也在遮罩之下。
        let barY = Int(V4ShellSnapshotScene.size.height) - 21 - 8
        XCTAssertLessThan(open.luminance(x: 195, y: barY), closed.luminance(x: 195, y: barY) - 0.05)
        // 菜单四项：新建聊天 / 新建群组 / 添加好友 / 扫一扫。
        XCTAssertGreaterThan(open.differingPixels(from: closed, in: menu), 1000)
    }

    static func cgImage(_ scene: V4ShellSnapshotScene.Scene, theme: V4Theme, scale: CGFloat = V4ShellSnapshotTests.scale) -> CGImage? {
        let view = V4ShellSnapshotScene(scene: scene)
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

/// 外壳快照场景：390×844（原型手机尺寸），顶部 50pt 为状态栏区域（只铺顶栏底色，不画时间与灵动岛）。
struct V4ShellSnapshotScene: View {
    enum Scene: String, CaseIterable {
        case chats
        case chatsPlus = "chats-plus"
        case contacts
        case settings
        case mine

        var tab: AppTab {
            switch self {
            case .chats, .chatsPlus: .chats
            case .contacts: .contacts
            case .settings: .settings
            case .mine: .mine
            }
        }

        var grouped: Bool { self == .settings || self == .mine }
    }

    static let size = CGSize(width: 390, height: 844)
    static let statusBarHeight: CGFloat = 50
    static let userName = "Lucía Gómez"

    let scene: Scene

    @Environment(\.v4Theme) private var theme
    @State private var search = ""

    var body: some View {
        VStack(spacing: 0) {
            (scene.grouped ? theme.surfaces.grouped : theme.colors.bg)
                .frame(height: Self.statusBarHeight)
            V4ShellFrame(
                selection: .constant(scene.tab),
                badgeCounts: [.chats: 3],
                selfAvatar: V4Avatar(name: Self.userName, colorIndex: 6, size: 24),
                plusMenuPresented: .constant(scene == .chatsPlus),
                plusMenuEntries: V4PlusMenuEntry.allCases,
                onPlusMenuEntry: { _ in }
            ) {
                root
            }
            .clipped()
        }
        .frame(width: Self.size.width, height: Self.size.height)
        .background(theme.colors.bg)
    }

    @ViewBuilder
    private var root: some View {
        switch scene {
        case .chats, .chatsPlus:
            V4TabRootPage {
                V4TopBar(AppTab.chats.title, leading: {
                    V4BarButton(.text(RedCodeL10n.string("v4_chats_edit"))) {}
                }, trailing: {
                    V4BarButton(.icon("plus")) {}
                })
            } content: {
                Color.clear.overlay(alignment: .top) { sampleChats }
            }
        case .contacts:
            V4TabRootPage {
                // 与 `ContactsHomeView` 的顶栏一致：左侧扫一扫，右侧“+”（那里是系统 Menu，离屏渲染画不出，这里只放外观）。
                V4TopBar(AppTab.contacts.title, leading: {
                    V4BarButton(.icon("ct_scan")) {}
                }, trailing: {
                    V4BarButtonLabel(icon: "plus")
                })
            } content: {
                Color.clear.overlay(alignment: .top) { sampleContacts }
            }
        case .settings:
            V4TabRootPage(style: .grouped) {
                V4TopBar(AppTab.settings.title, style: .grouped, leading: { EmptyView() }, trailing: { EmptyView() })
            } content: {
                Color.clear.overlay(alignment: .top) { sampleSettings }
            }
        case .mine:
            V4TabRootPage(style: .grouped) {
                V4MinePage.topBar(entries: Set(V4MineEntry.allCases)) { _ in }
            } content: {
                V4MinePage(
                    name: Self.userName,
                    username: "525512340000",
                    avatar: V4Avatar(name: Self.userName, colorIndex: 6, size: 96),
                    onSelect: { _ in }
                )
                .frame(maxHeight: .infinity, alignment: .top)
            }
        }
    }

    // MARK: 示意内容（真实应用里为 v3 页面）

    private var sampleChats: some View {
        let rows: [(String, Int, String, String, Int?)] = [
            ("Grupo Oficial de 67 Mall", 2, "beto: Gracias por la información", "16:15", 3),
            ("Ana López", 1, "Número de guía: MX7781203", "15:51", nil),
            ("Miguel", 4, "Ya quedó mi registro de hoy también", "15:20", nil),
            ("Equipo de operaciones", 5, "El cartel de hoy ya está actualizado", "14:02", nil),
            ("Carlos Ruiz", 7, "Perfecto, muchas gracias", "Ayer", nil),
            ("Sofía Hernández", 3, "Mensaje de voz", "Ayer", nil),
            ("VIP Clientes Monterrey", 6, "Pedro: ¿Hay envío a Saltillo?", "Lun", nil),
            ("Jorge", 2, "Ok, gracias", "11/12", nil),
            ("Lucía Torres", 1, "Te mando la factura mañana", "10/12", nil),
            ("Soporte Chatly", 5, "Tu solicitud fue atendida", "09/12", nil),
            ("Pedro Sánchez", 4, "Nos vemos el viernes", "08/12", nil),
        ]
        return VStack(spacing: 0) {
            V4SearchField("Buscar", text: $search)
                .padding(.horizontal, 16)
                .padding(.bottom, 6)
            ForEach(Array(rows.enumerated()), id: \.offset) { _, row in
                V4ListRow(
                    avatar: V4Avatar(name: row.0, colorIndex: row.1),
                    title: row.0,
                    subtitle: row.2,
                    meta: row.3,
                    badge: row.4
                )
            }
        }
    }

    private var sampleContacts: some View {
        let names = [
            "Ana López", "Beto Ramírez", "Carlos Ruiz", "Daniela Ortiz", "Elena Vargas", "Fernando Díaz",
            "Gabriela Soto", "Héctor Luna", "Irene Campos", "Jorge Medina", "Karla Ríos", "Luis Herrera",
        ]
        return VStack(spacing: 0) {
            V4SearchField("Buscar contactos", text: $search)
                .padding(.horizontal, 16)
                .padding(.bottom, 6)
            V4SettingsRow("Nuevos amigos", leading: .tinted("user_plus", .green), trailing: .badge(2))
            V4SettingsRow("Crear grupo", leading: .tinted("users", .teal), trailing: .chevron, separator: true)
            V4SettingsRow("Chats de grupo", leading: .tinted("chats", .blue), trailing: .chevron, separator: true)
            ForEach(Array(names.enumerated()), id: \.offset) { index, name in
                V4SettingsRow(
                    name,
                    leading: .avatar(V4Avatar(name: name, colorIndex: index % 7 + 1, size: 40)),
                    separator: true
                )
            }
        }
    }

    private var sampleSettings: some View {
        VStack(spacing: 0) {
            V4Section("Cuenta y preferencias") {
                V4SettingsRow("Cuenta y seguridad", leading: .tinted("shield", .yellow), trailing: .chevron)
                V4SettingsRow("Chat", leading: .tinted("chats", .blue), trailing: .chevron, separator: true)
                V4SettingsRow("Idioma", leading: .tinted("globe", .purple), trailing: .value("Español", chevron: true), separator: true)
                V4SettingsRow("Mis stickers", leading: .tinted("sticker", .orange), trailing: .chevron, separator: true)
            }
            V4Section("Notificaciones de mensajes") {
                V4SettingsRow("Recibir notificaciones", leading: .tinted("bell", .red), trailing: .toggle(.constant(true)))
                V4SettingsRow("Menciones", leading: .tinted("at", .indigo), trailing: .toggle(.constant(true)), separator: true)
                V4SettingsRow("Resumen de mensajes", leading: .tinted("text_size", .teal), trailing: .toggle(.constant(false)), separator: true)
            }
            V4Section("Privacidad") {
                V4SettingsRow("Confirmaciones de lectura", leading: .tinted("checks", .green), trailing: .toggle(.constant(true)))
                V4SettingsRow("Estado de escritura", leading: .tinted("keyboard", .gray), trailing: .toggle(.constant(true)), separator: true)
                V4SettingsRow("Descarga automática", leading: .tinted("download", .blue), trailing: .toggle(.constant(false)), separator: true)
            }
            V4Section("Soporte y comentarios") {
                V4SettingsRow("Información de la versión", leading: .tinted("info", .teal), trailing: .chevron)
                V4SettingsRow("Diagnóstico de red", leading: .tinted("wifi", .green), trailing: .chevron, separator: true)
                V4SettingsRow("Comentarios", leading: .tinted("help", .orange), trailing: .chevron, separator: true)
            }
            V4Section {
                V4SettingsRow("Cerrar sesión", tone: .danger, centered: true)
            }
        }
    }
}
