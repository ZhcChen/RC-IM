import SwiftUI

/// 组件画廊里的示例场景：每个场景宽 390pt（原型手机宽度），画廊与快照测试共用同一份内容。
/// 示例文案用西语（正常版默认语言），原型对照页 `capture-prototype.mjs` 使用相同文案。
public enum V4GalleryScene: String, CaseIterable, Identifiable, Sendable {
    case topBar = "topbar"
    case segmented
    case listRows = "list-rows"
    case settings
    case avatars
    case badgesButtons = "badges-buttons"
    case search
    case states
    case icons
    case bottomBar = "bottombar"
    case sheet
    case toast

    public var id: String { rawValue }

    public static let width: CGFloat = 390
}

/// 渲染单个示例场景（静态状态，动画只在交互时发生）。
public struct V4GallerySceneView: View {
    let scene: V4GalleryScene

    @Environment(\.v4Theme) private var theme
    @State private var pill = "all"
    @State private var tab = "media"
    @State private var bottom = "chats"
    @State private var linkPreview = true
    @State private var enterSends = false
    @State private var search = ""
    @State private var searchFilled = "pedido"

    public init(_ scene: V4GalleryScene) {
        self.scene = scene
    }

    public var body: some View {
        content
            .frame(width: V4GalleryScene.width, alignment: .topLeading)
            .background(sceneBackground)
    }

    private var sceneBackground: Color {
        switch scene {
        case .settings, .badgesButtons: theme.surfaces.grouped
        default: theme.colors.bg
        }
    }

    @ViewBuilder
    private var content: some View {
        switch scene {
        case .topBar: topBars
        case .segmented: segmented
        case .listRows: listRows
        case .settings: settings
        case .avatars: avatars
        case .badgesButtons: badgesButtons
        case .search: searchFields
        case .states: states
        case .icons: icons
        case .bottomBar: bottomBar
        case .sheet: sheet
        case .toast: toast
        }
    }

    private var topBars: some View {
        VStack(spacing: 0) {
            V4TopBar("Chats", leading: {
                V4BarButton(.text("Editar")) {}
            }, trailing: {
                V4BarButton(.icon("pencil")) {}
            })
            V4TopBar("Ajustes", style: .grouped, leading: {
                V4BarButton(.back(count: 3)) {}
            }, trailing: {
                V4BarButton(.icon("search")) {}
            })
            V4TopBar("Apariencia", style: .bordered, leading: {
                V4BarButton(.back(count: nil)) {}
            }, trailing: {
                V4BarButton(.text("Listo")) {}
            })
        }
    }

    private var segmented: some View {
        VStack(spacing: 12) {
            V4SegmentedControl(
                [
                    V4SegmentItem(id: "all", title: "Todos"),
                    V4SegmentItem(id: "unread", title: "No leídos", badge: 4),
                    V4SegmentItem(id: "groups", title: "Grupos"),
                ],
                selection: $pill
            )
            .padding(.horizontal, 16)
            V4SegmentedControl(
                [
                    V4SegmentItem(id: "media", title: "Fotos"),
                    V4SegmentItem(id: "files", title: "Archivos"),
                    V4SegmentItem(id: "links", title: "Enlaces"),
                    V4SegmentItem(id: "voice", title: "Voz"),
                ],
                selection: $tab,
                style: .underline
            )
        }
        .padding(.vertical, 12)
    }

    private var listRows: some View {
        VStack(spacing: 0) {
            V4ListRow(
                avatar: V4Avatar(name: "Ana López", colorIndex: 1, online: true),
                title: "Ana López",
                subtitle: "Hola, ¿ya salió mi pedido? 📦",
                meta: "10:24",
                badge: 2
            )
            V4ListRow(
                avatar: V4Avatar(name: "Grupo Ventas", colorIndex: 3),
                title: "Grupo Ventas",
                subtitle: "Miguel: La promoción empieza mañana",
                meta: "09:12",
                badge: 12,
                badgeMuted: true
            )
            V4ListRow(
                avatar: V4Avatar(name: "Carlos Ruiz", colorIndex: 4),
                title: "Carlos Ruiz",
                subtitle: "Gracias, quedo atento.",
                meta: "Ayer",
                separator: false
            )
        }
    }

    private var settings: some View {
        VStack(spacing: 0) {
            V4Section("Cuenta") {
                V4SettingsRow("Notificaciones", leading: .tinted("bell", .red), trailing: .value("Activadas", chevron: true)) {}
                V4SettingsRow("Privacidad", leading: .tinted("lock", .blue), trailing: .chevron, separator: true) {}
                V4SettingsRow(
                    "Apariencia",
                    leading: .tinted("palette", .purple),
                    trailing: .value(V4AccentName.localized(theme.accentID, language: .spanish), chevron: true),
                    separator: true
                ) {}
            }
            V4Section("Chats", footer: "Se muestra el título y la miniatura de la página.") {
                V4SettingsRow("Vista previa de enlaces", trailing: .toggle($linkPreview))
                V4SettingsRow("Enviar con Intro", subtitle: "Intro inserta un salto de línea", trailing: .toggle($enterSends), separator: true)
                V4SettingsRow("Solo contactos", trailing: .check(true), separator: true)
            }
            V4Section {
                V4SettingsRow("Cerrar sesión", tone: .danger, centered: true) {}
            }
        }
        .padding(.top, 4)
    }

    private var avatars: some View {
        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                ForEach(1 ... 7, id: \.self) { index in
                    V4Avatar(.initials(["AL", "MT", "GV", "CR", "SM", "JP", "LG"][index - 1], colorIndex: index), size: 46)
                }
            }
            HStack(spacing: 12) {
                V4Avatar(name: "Ana López", colorIndex: 1, size: 54, online: true)
                V4Avatar(.saved, size: 54)
                V4Avatar(.icon("archive", background: theme.colors.badgeMuted), size: 54)
                V4Avatar(name: "Sofía", colorIndex: 6, size: 36)
                V4Avatar(name: "Jorge", colorIndex: 2, size: 24)
            }
        }
        .padding(16)
    }

    private var badgesButtons: some View {
        VStack(alignment: .leading, spacing: 14) {
            HStack(spacing: 10) {
                V4Badge(count: 3)
                V4Badge(count: 12)
                V4Badge(count: 128, muted: true)
                V4Badge(count: 4, size: .small)
                V4Badge(count: 1200)
            }
            HStack(spacing: 10) {
                V4Button("Guardar") {}
                V4Button("Invitar", icon: "user_plus", kind: .ghost) {}
                V4Button("Eliminar", kind: .danger) {}
            }
            V4Button("Continuar", size: .large) {}
            V4Button("Continuar", size: .large) {}.disabled(true)
            HStack(spacing: 8) {
                V4Button("Cancelar", kind: .secondary, size: .alert) {}
                V4Button("Aceptar", size: .alert) {}
            }
        }
        .padding(16)
    }

    private var searchFields: some View {
        VStack(spacing: 10) {
            V4SearchField("Buscar", text: $search)
            V4SearchField("Buscar", text: $searchFilled)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 12)
    }

    private var states: some View {
        VStack(spacing: 0) {
            V4EmptyState(icon: "chats", title: "Sin chats", message: "Empieza una conversación con tus contactos.", actionTitle: "Nuevo chat") {}
            V4ErrorState(title: "No se pudo cargar", message: "Revisa tu conexión e inténtalo de nuevo.", retryTitle: "Reintentar") {}
            V4Loading("Cargando…")
        }
    }

    private var icons: some View {
        let names = ["search", "settings", "chats", "bell", "user", "lock"]
        return VStack(alignment: .leading, spacing: 10) {
            ForEach([16, 20, 24, 40] as [CGFloat], id: \.self) { size in
                HStack(spacing: 14) {
                    ForEach(names, id: \.self) { name in
                        V4Icon(name, points: size)
                            .frame(width: 40, height: 40)
                    }
                }
                .foregroundColor(theme.colors.text)
            }
        }
        .padding(16)
    }

    private var bottomBar: some View {
        ZStack(alignment: .bottom) {
            VStack(spacing: 0) {
                V4ListRow(avatar: V4Avatar(name: "Ana López", colorIndex: 1), title: "Ana López", subtitle: "Hola, ¿ya salió mi pedido? 📦", meta: "10:24")
                V4ListRow(avatar: V4Avatar(name: "Grupo Ventas", colorIndex: 3), title: "Grupo Ventas", subtitle: "Miguel: La promoción empieza mañana", meta: "09:12")
            }
            .frame(maxHeight: .infinity, alignment: .top)
            V4BottomBar(
                [
                    V4BottomBarItem(id: "chats", title: "Chats", icon: "chats", badge: 5),
                    V4BottomBarItem(id: "contacts", title: "Contactos", icon: "user"),
                    V4BottomBarItem(id: "settings", title: "Ajustes", icon: "settings"),
                    V4BottomBarItem(id: "profile", title: "Yo", avatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 24)),
                ],
                selection: $bottom
            )
        }
        .frame(height: 200)
    }

    private var sheet: some View {
        ZStack(alignment: .bottom) {
            V4ListRow(avatar: V4Avatar(name: "Ana López", colorIndex: 1), title: "Ana López", subtitle: "Hola, ¿ya salió mi pedido? 📦", meta: "10:24")
                .frame(maxHeight: .infinity, alignment: .top)
            theme.colors.overlay
            V4ActionSheetPanel(
                title: "https://chatly.example/promo",
                actions: [
                    V4SheetAction("Abrir", icon: "globe") {},
                    V4SheetAction("Copiar enlace", icon: "copy") {},
                    V4SheetAction("Eliminar", icon: "trash", danger: true) {},
                ],
                cancelTitle: "Cancelar",
                dismiss: {}
            )
        }
        .frame(height: 360)
    }

    private var toast: some View {
        ZStack(alignment: .top) {
            V4ListRow(avatar: V4Avatar(name: "Ana López", colorIndex: 1), title: "Ana López", subtitle: "Hola, ¿ya salió mi pedido? 📦", meta: "10:24")
            V4ToastView("Enlace copiado")
                .padding(.top, 20)
        }
        .frame(height: 110, alignment: .top)
    }
}

/// 组件预览：顶部切换主题模式、主色、字号档，下方列出全部示例场景。
/// 调试时可由 SwiftUI Preview 打开，或在调试入口里 `V4GalleryView()` 推入。
public struct V4GalleryView: View {
    @StateObject private var store: V4AppearanceStore

    public init(store: V4AppearanceStore? = nil) {
        _store = StateObject(wrappedValue: store ?? V4AppearanceStore())
    }

    public var body: some View {
        V4GalleryContent(store: store)
            .v4Themed(store)
    }
}

private struct V4GalleryContent: View {
    @ObservedObject var store: V4AppearanceStore
    @Environment(\.v4Theme) private var theme
    @State private var showSheet = false
    @State private var toast: String?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                controls
                ForEach(V4GalleryScene.allCases) { scene in
                    Text(verbatim: scene.rawValue)
                        .font(theme.font(.xs, weight: .semibold))
                        .foregroundColor(theme.colors.textSecondary)
                        .padding(EdgeInsets(top: 18, leading: 16, bottom: 6, trailing: 16))
                    V4GallerySceneView(scene)
                        .frame(maxWidth: .infinity)
                }
                Color.clear.frame(height: 40)
            }
        }
        .background(theme.surfaces.grouped.ignoresSafeArea())
        .v4ActionSheet(
            isPresented: $showSheet,
            title: "https://chatly.example/promo",
            actions: [
                V4SheetAction("Copiar enlace", icon: "copy") { toast = "Enlace copiado" },
                V4SheetAction("Eliminar", icon: "trash", danger: true) {},
            ]
        )
        .v4Toast($toast)
    }

    private var controls: some View {
        VStack(alignment: .leading, spacing: 12) {
            V4SegmentedControl(
                V4ThemeMode.allCases.map { V4SegmentItem(id: $0, title: RedCodeL10n.string($0.titleKey)) },
                selection: Binding(get: { store.themeMode }, set: { store.selectThemeMode($0) })
            )
            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 10) {
                    ForEach(V4Tokens.accents) { accent in
                        Button { store.selectAccent(accent.id) } label: {
                            VStack(spacing: 4) {
                                Circle()
                                    .fill(theme.isDark ? accent.dark.accent : accent.light.accent)
                                    .frame(width: 32, height: 32)
                                    .overlay(
                                        Circle()
                                            .stroke(theme.colors.text, lineWidth: store.accentID == accent.id ? 2 : 0)
                                            .padding(-3)
                                    )
                                Text(verbatim: V4AccentName.localized(accent.id))
                                    .font(theme.font(.xs))
                                    .foregroundColor(theme.colors.textSecondary)
                            }
                        }
                        .buttonStyle(.plain)
                    }
                }
                .padding(.horizontal, 4)
                .padding(.vertical, 4)
            }
            V4SegmentedControl(
                V4FontScale.allCases.map { V4SegmentItem(id: $0, title: RedCodeL10n.string($0.titleKey)) },
                selection: Binding(get: { store.fontScale }, set: { store.selectFontScale($0) })
            )
            HStack(spacing: 10) {
                V4Button("Sheet", kind: .ghost) { showSheet = true }
                V4Button("Toast", kind: .ghost) { toast = "Enlace copiado" }
            }
        }
        .padding(16)
    }
}

#if DEBUG
struct V4GalleryView_Previews: PreviewProvider {
    static var previews: some View {
        Group {
            V4GallerySceneView(.settings).v4Theme(.light)
            V4GallerySceneView(.settings).v4Theme(V4Theme(isDark: true, accentID: "violet"))
            V4GallerySceneView(.bottomBar).v4Theme(V4Theme(isDark: false, accentID: "orange", fontScale: .large))
        }
        .previewLayout(.sizeThatFits)
    }
}
#endif
