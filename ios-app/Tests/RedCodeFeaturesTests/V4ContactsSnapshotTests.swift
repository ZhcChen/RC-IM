import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 联系人快照（011 T028，不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把联系人各页渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_CONTACTS_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照，
///   原型图由 docs/reviews/assets/2026-11-20-v4-contacts-ios/capture-prototype.mjs 生成。
///
/// 画的是真实的页面部件（`V4ContactsTabContent`、`V4FriendRequestsContent`、`V4AddFriendContent`、
/// `V4UserProfileContent`、`V4RemarkEditContent`、`V4BlockedUsersContent`）与真实的行模型 / 在线状态控制器
/// （`PresenceController` 用假接口预先查询一轮）；离屏渲染画不了 ScrollView 与平台输入框，`v4StaticRendering` 下改为静态堆叠。
@MainActor
final class V4ContactsSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)
    static let statusBarHeight: CGFloat = 50

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_CONTACTS_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-contacts", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderContactsSnapshots() async throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let presence = await V4ContactsFixtures.presenceController()
        var rendered: [String] = []
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4ContactsScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme, presence: presence), "\(scene.rawValue) 渲染失败")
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
        XCTAssertEqual(rendered.count, V4ChatSnapshotTests.variants.count * V4ContactsScene.Scene.allCases.count)
    }

    /// 资料页：好友显示手机号行，对方隐藏手机号时该区域不同；被隐私拒绝的非好友显示红色说明条。
    func testProfilePrivacyStatesDiffer() async throws {
        let theme = V4Theme(isDark: false)
        let presence = await V4ContactsFixtures.presenceController()
        let friend = try V4TestPixels(XCTUnwrap(Self.cgImage(.profileFriend, theme: theme, presence: presence, scale: 1)))
        let hidden = try V4TestPixels(XCTUnwrap(Self.cgImage(.profileHidden, theme: theme, presence: presence, scale: 1)))
        XCTAssertGreaterThan(friend.differingPixels(from: hidden, in: CGRect(x: 0, y: 300, width: 390, height: 300)), 500)
        let stranger = try V4TestPixels(XCTUnwrap(Self.cgImage(.profileStranger, theme: theme, presence: presence, scale: 1)))
        let rejected = try V4TestPixels(XCTUnwrap(Self.cgImage(.profileRejected, theme: theme, presence: presence, scale: 1)))
        XCTAssertGreaterThan(stranger.differingPixels(from: rejected, in: CGRect(x: 0, y: 280, width: 390, height: 140)), 500)
    }

    /// 联系人页：在线联系人头像带绿点、深色主题整体变暗。
    func testContactsTabFollowsTheme() async throws {
        let presence = await V4ContactsFixtures.presenceController()
        let light = try V4TestPixels(XCTUnwrap(Self.cgImage(.contacts, theme: V4Theme(isDark: false), presence: presence, scale: 1)))
        let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(.contacts, theme: V4Theme(isDark: true), presence: presence, scale: 1)))
        XCTAssertGreaterThan(light.luminance(x: 200, y: 62), 0.9)
        XCTAssertLessThan(dark.luminance(x: 200, y: 62), 0.25)
    }

    static func cgImage(
        _ scene: V4ContactsScene.Scene,
        theme: V4Theme,
        presence: PresenceController,
        scale: CGFloat = V4ChatSnapshotTests.scale
    ) -> CGImage? {
        let view = V4ContactsScene(scene: scene)
            .v4Theme(theme)
            .presenceController(presence)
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

struct V4ContactsScene: View {
    enum Scene: String, CaseIterable {
        case contacts
        case requests
        case requestsOut = "requests-out"
        case add
        case addResult = "add-result"
        case addRejected = "add-rejected"
        case profileFriend = "profile-friend"
        case profileStranger = "profile-stranger"
        case profileHidden = "profile-hidden"
        case profileRejected = "profile-rejected"
        case remark
        case blocked
    }

    let scene: Scene

    @Environment(\.v4Theme) private var theme

    private var grouped: Bool { scene != .contacts }

    var body: some View {
        VStack(spacing: 0) {
            (grouped ? theme.surfaces.grouped : theme.colors.bg).frame(height: V4ContactsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4ContactsSnapshotTests.size.width, height: V4ContactsSnapshotTests.size.height)
        .background(grouped ? theme.surfaces.grouped : theme.colors.bg)
    }

    @ViewBuilder
    private var content: some View {
        let data = V4ContactsFixtures.self
        switch scene {
        case .contacts:
            V4ShellFrame(
                selection: .constant(.contacts),
                badgeCounts: [.chats: 3, .contacts: 2],
                selfAvatar: V4Avatar(name: "Lucía Gómez", colorIndex: 6, size: 24),
                plusMenuPresented: .constant(false),
                plusMenuEntries: V4PlusMenuEntry.allCases,
                onPlusMenuEntry: { _ in }
            ) {
                V4ContactsTabContent(
                    contacts: data.contacts,
                    query: .constant(""),
                    entries: .init(pendingRequests: 2, blockedCount: 2, groupsEnabled: true, scanEnabled: true),
                    isLoading: false,
                    errorMessage: nil,
                    actions: .init(),
                    now: data.now
                ) { contact in
                    data.avatar(contact.userID, contact.nickname ?? contact.username, size: 42, presence: true)
                }
            }
            .clipped()
        case .requests, .requestsOut:
            V4FriendRequestsContent(
                tab: .constant(scene == .requests ? .incoming : .outgoing),
                incoming: data.incoming,
                outgoing: data.outgoing,
                canWithdraw: true,
                submittingIDs: [],
                isLoading: false,
                errorMessage: nil,
                actions: .init(),
                now: data.now,
                calendar: V4ChatSnapshotData.calendar
            ) { user in
                data.avatar(user.id, user.displayName, size: 46)
            }
        case .add:
            V4AddFriendContent(
                mode: .constant(.phone), input: .constant(""), phonePrefix: "🇲🇽 +52", inputError: nil,
                phase: .idle, results: [], cardState: { _ in .add },
                actions: .init(scan: {}, myQRCode: nil)
            ) { user in data.avatar(user.id, user.displayName, size: 64) }
        case .addResult, .addRejected:
            V4AddFriendContent(
                mode: .constant(.phone), input: .constant("55 9876 1234"), phonePrefix: "🇲🇽 +52", inputError: nil,
                phase: .results, results: [data.pedro],
                cardState: { _ in scene == .addRejected ? .privacyRejected : .add },
                actions: .init()
            ) { user in data.avatar(user.id, user.displayName, size: 64) }
        case .profileFriend, .profileStranger, .profileHidden, .profileRejected:
            let model = data.profile(scene)
            V4UserProfileContent(model: model, actions: .init()) {
                data.avatar(model.userID, model.originalName ?? model.title, size: 96, presence: true)
            }
        case .remark:
            V4RemarkEditContent(
                nickname: "Ana López", username: "525512349876", draft: .constant("VIP · CDMX"), hasRemark: true,
                isSaving: false, errorMessage: nil, onBack: {}, onSave: {}, onClear: {}
            ) { data.avatar("u-ana", "Ana López", size: 64) }
        case .blocked:
            V4BlockedUsersContent(
                users: data.blocked, operatingUserID: nil, isLoading: false, errorMessage: nil,
                onBack: {}, onOpen: { _ in }, onUnblock: { _ in }, onRetry: {}, now: data.now
            ) { user in data.avatar(user.userID, user.displayName, size: 42) }
        }
    }
}

// MARK: - 示例数据（对应原型 `contacts.js` 的 U / incoming / outgoing / blocked，文案用西语）

@MainActor
enum V4ContactsFixtures {
    static var now: Date { V4ChatSnapshotData.at(20, 16, 20) }

    /// 头像色号对应原型 `av`。
    static let colors: [String: Int] = [
        "u-alvaro": 3, "u-beto": 2, "u-carlos": 7, "u-daniela": 7, "u-elena": 6, "u-fer": 4, "u-gaby": 1,
        "u-ana": 1, "u-miguel": 4, "u-rosa": 1, "u-luis": 4, "u-karla": 3, "u-valeria": 5, "u-diego": 2,
        "u-pedro": 6, "u-promo": 2, "u-tomas": 7,
    ]

    static func avatar(_ userID: String, _ name: String, size: CGFloat, presence: Bool = false) -> V4ChatAvatarView {
        V4ChatAvatarView(
            subject: .user(id: userID), objectKey: nil, avatarURL: nil, name: name,
            colorSeed: "seed-\(colors[userID] ?? 1)", size: size, presenceUserID: presence ? userID : nil
        )
    }

    static let contacts: [ContactSummary] = [
        ContactSummary(userID: "u-alvaro", username: "525533331111", nickname: "Alvaro"),
        ContactSummary(userID: "u-beto", username: "525544100022", nickname: "beto"),
        ContactSummary(userID: "u-carlos", username: "528122334455", nickname: "Carlos Ruiz"),
        ContactSummary(userID: "u-daniela", username: "522223456789", nickname: "Daniela Ortiz"),
        ContactSummary(userID: "u-elena", username: "525520203030", nickname: "Elena Vargas"),
        ContactSummary(userID: "u-fer", username: "528177889900", nickname: "Fernando Díaz"),
        ContactSummary(userID: "u-gaby", username: "523355667788", nickname: "Gabriela Ruiz", remark: "Proveedor · Guadalajara"),
        ContactSummary(userID: "u-miguel", username: "525533441200", nickname: "miguel", remark: "Cliente frecuente"),
        ContactSummary(userID: "u-ana", username: "525512349876", nickname: "Ana López", remark: "VIP · CDMX"),
    ]

    /// 在线状态：用假接口跑一轮真实的 `PresenceController.refresh`。
    static func presenceController() async -> PresenceController {
        let reference = now
        let entries: [UserPresence] = [
            UserPresence(userID: "u-alvaro", online: false, lastSeenAt: reference.addingTimeInterval(-2 * 3600)),
            UserPresence(userID: "u-beto", online: true),
            UserPresence(userID: "u-carlos", online: false, lastSeenAt: reference.addingTimeInterval(-20 * 3600)),
            UserPresence(userID: "u-daniela", online: false, lastSeenAt: nil, lastSeenBucket: "within_week"),
            UserPresence(userID: "u-elena", online: false, lastSeenAt: reference.addingTimeInterval(-30)),
            UserPresence(userID: "u-fer", online: true),
            UserPresence(userID: "u-gaby", online: false, lastSeenAt: reference.addingTimeInterval(-3600)),
            UserPresence(userID: "u-miguel", online: false, lastSeenAt: reference.addingTimeInterval(-5 * 60)),
            UserPresence(userID: "u-ana", online: true),
            UserPresence(userID: "u-pedro", online: false, lastSeenAt: nil, lastSeenBucket: "recently"),
        ]
        let controller = PresenceController(api: SnapshotPresenceAPI(entries: entries), tokenProvider: { "t" }, clock: { reference })
        await controller.refresh(userIDs: entries.map(\.userID))
        return controller
    }

    static let me = AuthUser(id: "me", username: "525512340000", nickname: "Lucía Gómez")

    static func user(_ id: String, _ name: String, _ username: String) -> AuthUser {
        AuthUser(id: id, username: username, nickname: name)
    }

    static var incoming: [FriendRequestInfo] {
        [
            FriendRequestInfo(id: "i1", requester: user("u-rosa", "Rosa Méndez", "522211882299"), addressee: me, status: .pending,
                              message: "Hola, soy Rosa de la tienda de Puebla 👋", createdAt: V4ChatSnapshotData.at(20, 10, 24), isIncoming: true),
            FriendRequestInfo(id: "i2", requester: user("u-luis", "Luis Ortega", "526641239876"), addressee: me, status: .pending,
                              message: "Soy Luis, quiero consultar precios de mayoreo", createdAt: V4ChatSnapshotData.at(19, 18, 2), isIncoming: true),
            FriendRequestInfo(id: "i3", requester: user("u-beto", "beto", "525544100022"), addressee: me, status: .accepted,
                              message: "Hola, te vi en el grupo de 67 Mall", createdAt: V4ChatSnapshotData.at(8, 12, 0),
                              respondedAt: V4ChatSnapshotData.at(20, 11, 5), isIncoming: true),
            FriendRequestInfo(id: "i4", requester: user("u-karla", "Karla Jiménez", "525560607070"), addressee: me, status: .declined,
                              message: "Buenas tardes", createdAt: V4ChatSnapshotData.at(2, 9, 0),
                              respondedAt: V4ChatSnapshotData.at(19, 21, 40), isIncoming: true),
        ]
    }

    static var outgoing: [FriendRequestInfo] {
        [
            FriendRequestInfo(id: "o1", requester: me, addressee: user("u-valeria", "Valeria Torres", "525544556677"), status: .pending,
                              message: "Hola, soy Lucía de 67 Mall", createdAt: V4ChatSnapshotData.at(20, 9, 30)),
            FriendRequestInfo(id: "o2", requester: me, addressee: user("u-alvaro", "Alvaro", "525533331111"), status: .accepted,
                              message: "Hola Alvaro, soy Lucía de 67 Mall", createdAt: V4ChatSnapshotData.at(5, 11, 0),
                              respondedAt: V4ChatSnapshotData.at(6, 9, 12)),
            FriendRequestInfo(id: "o3", requester: me, addressee: user("u-diego", "Diego Ramírez", "528130304040"), status: .withdrawn,
                              message: "Hola Diego", createdAt: V4ChatSnapshotData.at(1, 11, 0),
                              respondedAt: V4ChatSnapshotData.at(3, 18, 0)),
        ]
    }

    static let pedro = AuthUser(id: "u-pedro", username: "525598761234", nickname: "Pedro Sánchez", phone: "525598761234")

    static var blocked: [BlockedUserInfo] {
        [
            BlockedUserInfo(userID: "u-promo", username: "525500009999", nickname: "Promo Ofertas MX", blockedAt: "2026-11-12T10:00:00Z"),
            BlockedUserInfo(userID: "u-tomas", username: "525510102020", nickname: "Tomás Vega", blockedAt: "2026-10-28T10:00:00Z"),
        ]
    }

    static func profile(_ scene: V4ContactsScene.Scene) -> V4UserProfileModel {
        let online = V4LastSeen(presence: UserPresence(userID: "u-ana", online: true), now: now)
        switch scene {
        case .profileStranger, .profileRejected:
            return V4UserProfileModel(
                userID: "u-pedro", title: "Pedro Sánchez", originalName: nil, username: "525598761234", showsUsername: true,
                relation: .none, remark: nil,
                phone: scene == .profileStranger ? V4PhoneFormatter.display(pedro.phone) : nil,
                lastSeen: V4LastSeen(presence: UserPresence(userID: "u-pedro", online: false, lastSeenBucket: "recently"), now: now),
                isBlocked: false, privacyRejected: scene == .profileRejected,
                canSendFriendRequest: scene == .profileStranger, isSubmitting: false, errorMessage: nil
            )
        case .profileHidden:
            // 好友，但对方把手机号与最后在线都设为“没有人”：服务端不返回 phone，在线状态只有模糊档位。
            return V4UserProfileModel(
                userID: "u-daniela", title: "Daniela Ortiz", originalName: nil, username: "522223456789", showsUsername: true,
                relation: .friend, remark: nil, phone: nil,
                lastSeen: V4LastSeen(presence: UserPresence(userID: "u-daniela", online: false, lastSeenBucket: "within_week"), now: now),
                isBlocked: false, privacyRejected: false, canSendFriendRequest: false, isSubmitting: false, errorMessage: nil
            )
        default:
            return V4UserProfileModel(
                userID: "u-ana", title: "VIP · CDMX", originalName: "Ana López", username: "525512349876", showsUsername: true,
                relation: .friend, remark: "VIP · CDMX", phone: V4PhoneFormatter.display("525512349876"),
                lastSeen: online, isBlocked: false, privacyRejected: false, canSendFriendRequest: false,
                isSubmitting: false, errorMessage: nil
            )
        }
    }
}

actor SnapshotPresenceAPI: PresenceAPIService {
    let entries: [UserPresence]
    init(entries: [UserPresence]) { self.entries = entries }

    func fetchPresence(userIDs: [String], token: String) async throws -> [UserPresence] {
        entries.filter { userIDs.contains($0.userID) }
    }
}
