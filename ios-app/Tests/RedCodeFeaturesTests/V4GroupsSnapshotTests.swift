import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 群组快照（011 T029，不启动 Simulator）：在 macOS 宿主上用 `ImageRenderer` 把群组各页渲染成 PNG。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_GROUPS_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-<场景>-<变体>.png`），与原型截图并排对照，
///   原型图由 docs/reviews/assets/2026-11-20-v4-groups-ios/capture-prototype.mjs 生成。
///
/// 画的是真实页面部件（`V4GroupListContent`、`V4GroupPickContent`、`V4GroupCreateInfoContent`、`V4GroupProfileContent`、
/// `V4GroupMembersContent`、`V4GroupManageContent`、`V4GroupRequestsContent`、`V4InviteLinksContent`、`V4GroupJoinContent`），
/// 模型由真实的纯逻辑（成员行、链接状态、加群状态）生成。
@MainActor
final class V4GroupsSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)
    static let statusBarHeight: CGFloat = 50

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_GROUPS_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-groups", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderGroupsSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered: [String] = []
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4GroupsScene.Scene.allCases {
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
        XCTAssertEqual(rendered.count, V4ChatSnapshotTests.variants.count * V4GroupsScene.Scene.allCases.count)
    }

    /// 群主 / 管理员与普通成员看到的群资料不同（管理入口、邀请链接行）；邀请链接各状态、加群页各状态画面不同。
    func testRoleAndStateVariantsDiffer() throws {
        let theme = V4Theme(isDark: false)
        func pixels(_ scene: V4GroupsScene.Scene) throws -> V4TestPixels {
            try V4TestPixels(XCTUnwrap(Self.cgImage(scene, theme: theme, scale: 1)))
        }
        let admin = try pixels(.profileAdmin)
        let member = try pixels(.profileMember)
        XCTAssertGreaterThan(admin.differingPixels(from: member, in: CGRect(x: 0, y: 200, width: 390, height: 400)), 500)
        let active = try pixels(.invite)
        let empty = try pixels(.inviteEmpty)
        XCTAssertGreaterThan(active.differingPixels(from: empty, in: CGRect(x: 0, y: 100, width: 390, height: 300)), 500)
        let ok = try pixels(.joinOk)
        let expired = try pixels(.joinExpired)
        XCTAssertGreaterThan(ok.differingPixels(from: expired, in: CGRect(x: 0, y: 100, width: 390, height: 400)), 500)
    }

    func testThemeFollowsDarkMode() throws {
        let light = try V4TestPixels(XCTUnwrap(Self.cgImage(.groups, theme: V4Theme(isDark: false), scale: 1)))
        let dark = try V4TestPixels(XCTUnwrap(Self.cgImage(.groups, theme: V4Theme(isDark: true), scale: 1)))
        XCTAssertGreaterThan(light.luminance(x: 200, y: 62), 0.85)
        XCTAssertLessThan(dark.luminance(x: 200, y: 62), 0.25)
    }

    static func cgImage(_ scene: V4GroupsScene.Scene, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4GroupsScene(scene: scene)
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

struct V4GroupsScene: View {
    enum Scene: String, CaseIterable {
        case groups
        case groupsEmpty = "groups-empty"
        case newPick = "new-pick"
        case newInfo = "new-info"
        case profileAdmin = "profile-admin"
        case profileMember = "profile-member"
        case members
        case membersRemove = "members-remove"
        case add
        case manage
        case requests
        case transfer
        case invite
        case inviteStates = "invite-states"
        case inviteEmpty = "invite-empty"
        case joinOk = "join-ok"
        case joinReview = "join-review"
        case joinPending = "join-pending"
        case joinMember = "join-member"
        case joinFull = "join-full"
        case joinExpired = "join-expired"
        case joinRevoked = "join-revoked"
        case joinBanned = "join-banned"
        case joinNotFound = "join-not-found"
        case joinInput = "join-input"
    }

    let scene: Scene
    @Environment(\.v4Theme) private var theme

    private var plain: Bool { [.newPick, .newInfo, .membersRemove, .add].contains(scene) }

    var body: some View {
        VStack(spacing: 0) {
            (plain ? theme.colors.bg : theme.surfaces.grouped).frame(height: V4GroupsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4GroupsSnapshotTests.size.width, height: V4GroupsSnapshotTests.size.height)
        .background(plain ? theme.colors.bg : theme.surfaces.grouped)
    }

    @ViewBuilder
    private var content: some View {
        let data = V4GroupsFixtures.self
        let avatars = V4GroupAvatars()
        switch scene {
        case .groups, .groupsEmpty:
            V4GroupListContent(
                items: scene == .groups ? data.groups : [], tab: .constant(.joined), query: .constant(""),
                pendingInvitations: 2, isLoading: false, errorMessage: nil, actions: .init(), avatars: avatars
            )
        case .newPick:
            V4GroupPickContent(
                title: "Nuevo grupo", subtitle: "2 / 200 seleccionados", placeholder: "Elige a quién agregar al grupo",
                people: data.people, selected: ["u-ana", "u-miguel"], query: .constant(""),
                primaryTitle: "Siguiente", footerAction: nil, nextAction: {}, onBack: {}, onToggle: { _ in }, avatars: avatars
            )
        case .newInfo:
            V4GroupCreateInfoContent(
                name: .constant("Clientes Guadalajara"), description: .constant(""), photo: nil,
                members: data.people.filter { ["u-ana", "u-miguel"].contains($0.userID) },
                selfName: "Lucía Gómez", selfID: "me", isSaving: false, errorMessage: nil,
                onBack: {}, onEditMembers: {}, onPickPhoto: {}, onCreate: {}, avatars: avatars
            )
        case .profileAdmin, .profileMember:
            V4GroupProfileContent(model: data.profile(admin: scene == .profileAdmin), memberQuery: .constant(""), actions: .init(), avatars: avatars)
        case .members:
            V4GroupMembersContent(
                members: data.rows(viewerAdmin: true), memberCount: 15, query: .constant(""),
                permissions: V4GroupPermissions(role: .admin), isLoading: false, actions: .init(), avatars: avatars
            )
        case .membersRemove:
            V4GroupPickContent(
                title: "Quitar miembros", subtitle: "1 seleccionados", placeholder: "Elige miembros para quitar",
                people: data.rows(viewerAdmin: true).map { V4GroupPickPerson(row: $0, disabledNote: $0.role == .owner || $0.isSelf ? "No se puede quitar" : nil) },
                selected: ["m-pedro"], query: .constant(""), primaryTitle: "Quitar (1)",
                footerAction: {}, nextAction: nil, onBack: {}, onToggle: { _ in }, avatars: avatars
            )
        case .add:
            V4GroupPickContent(
                title: "Agregar miembros", subtitle: "1 seleccionados", placeholder: "Elige contactos para agregar",
                people: data.people.map { V4GroupPickPerson(contact: data.contact($0.userID), disabledNote: $0.userID == "u-ana" ? "Ya está en el grupo" : nil) },
                selected: ["u-carlos"], query: .constant(""),
                note: "Este grupo requiere aprobar las invitaciones. Tus contactos entran cuando un admin acepte.",
                primaryTitle: "Enviar invitación (1)", footerAction: {}, nextAction: nil, onBack: {}, onToggle: { _ in }, avatars: avatars
            )
        case .manage:
            V4GroupManageContent(model: data.manage, actions: .init(), avatars: avatars)
        case .requests:
            V4GroupRequestsContent(
                items: data.requests, tab: .constant(.pending), joinApprovalRequired: true, busyIDs: [],
                errorMessage: nil, actions: .init(), avatars: avatars
            )
        case .transfer:
            V4GroupPage(title: "Transferir propiedad", onBack: {}) { EmptyView() } content: {
                V4Section("Elige al nuevo propietario", footer: "Tras transferirla serás un miembro normal y perderás los privilegios de propietario.") {
                    ForEach(Array(data.rows(viewerAdmin: true).filter { !$0.isSelf && $0.role != .owner }.prefix(6).enumerated()), id: \.element.id) { index, row in
                        V4GroupMemberRow(model: row, separator: index > 0, action: {}) { avatars.user(row.userID, row.title, size: 42) }
                    }
                }
            }
        case .invite, .inviteStates, .inviteEmpty:
            data.invite(scene)
        case .joinOk, .joinReview, .joinPending, .joinMember, .joinFull, .joinExpired, .joinRevoked, .joinBanned, .joinNotFound, .joinInput:
            V4GroupJoinContent(
                input: scene == .joinInput ? .constant("https://im.chatly.mx/g/\(V4GroupsFixtures.code)") : nil,
                inputInvalid: false, phase: data.joinPhase(scene), isSubmitting: false, notice: nil, actions: .init(), avatars: avatars
            )
        }
    }
}

// MARK: - 示例数据（对应原型 `groups.js` 的 g67 / JOIN，文案用西语）

@MainActor
enum V4GroupsFixtures {
    static let code = "Qm3n0b2tV1x7Yc9KpL4s_w"
    static let site = URL(string: "https://im.chatly.mx")
    static var now: Date { V4ChatSnapshotData.at(20, 16, 20) }

    static let groups: [V4GroupListItem] = [
        V4GroupListItem(roomID: "g67", name: "67 Mall Oficial", memberCount: 2318),
        V4GroupListItem(roomID: "g-ops", name: "Operación 67 Mall", memberCount: 6, isOwner: true),
        V4GroupListItem(roomID: "g-vip", name: "VIP Clientes Monterrey", memberCount: 356, isMuted: true),
        V4GroupListItem(roomID: "g-gdl", name: "Ofertas Guadalajara", memberCount: 512),
    ]

    static let contacts: [ContactSummary] = [
        ContactSummary(userID: "u-ana", username: "525512349876", nickname: "Ana López", remark: "VIP · CDMX"),
        ContactSummary(userID: "u-carlos", username: "525533445566", nickname: "Carlos Ruiz"),
        ContactSummary(userID: "u-fer", username: "525560607070", nickname: "Fernanda Ruiz"),
        ContactSummary(userID: "u-laura", username: "525511119090", nickname: "Laura Díaz"),
        ContactSummary(userID: "u-miguel", username: "525566778899", nickname: "miguel", remark: "Cliente frecuente"),
        ContactSummary(userID: "u-sofia", username: "525587654321", nickname: "Sofía Hernández"),
        ContactSummary(userID: "u-vale", username: "525580809090", nickname: "Valeria Torres"),
    ]

    static func contact(_ id: String) -> ContactSummary { contacts.first { $0.userID == id }! }

    static var people: [V4GroupPickPerson] {
        contacts.map { V4GroupPickPerson(contact: $0) }.sorted { $0.title.localizedStandardCompare($1.title) == .orderedAscending }
    }

    static let members: [RoomMember] = [
        RoomMember(userID: "m-admin", username: "525500006700", nickname: "67 Administración", role: "owner"),
        RoomMember(userID: "me", username: "525512340000", nickname: "Lucía Gómez", role: "admin"),
        RoomMember(userID: "m-laura", username: "525511119090", nickname: "Laura Díaz", role: "admin"),
        RoomMember(userID: "m-beto", username: "525544100022", nickname: "beto"),
        RoomMember(userID: "u-ana", username: "525512349876", nickname: "Ana López"),
        RoomMember(userID: "m-alvaro", username: "525533331111", nickname: "Alvaro"),
        RoomMember(userID: "u-sofia", username: "525587654321", nickname: "Sofía Hernández"),
        RoomMember(userID: "u-miguel", username: "525566778899", nickname: "miguel"),
        RoomMember(userID: "m-pedro", username: "525520203030", nickname: "Pedro Gómez"),
        RoomMember(userID: "m-diego", username: "", nickname: "Diego Martínez"),
        RoomMember(userID: "m-fer", username: "525560607070", nickname: "Fernanda Ruiz"),
        RoomMember(userID: "m-vale", username: "525580809090", nickname: "Valeria Torres"),
    ]

    static func rows(viewerAdmin: Bool) -> [V4GroupMemberRowModel] {
        let policy = GroupPolicy(currentUserID: "me", ownerID: "m-admin", adminIDs: viewerAdmin ? ["me", "m-laura"] : ["m-laura"], memberRole: viewerAdmin ? "admin" : "member")
        let list = viewerAdmin ? members : members.map { $0.userID == "me" ? RoomMember(userID: "me", username: $0.username, nickname: $0.nickname) : $0 }
        return V4GroupMemberRowModel.rows(
            members: list, policy: policy,
            remarks: ["u-ana": "VIP · CDMX", "u-miguel": "Cliente frecuente"],
            mutedUserIDs: ["m-pedro", "m-diego"]
        )
    }

    static func profile(admin: Bool) -> V4GroupProfileModel {
        V4GroupProfileModel(
            roomID: "g67", name: "67 Mall Oficial", memberCount: 2318, avatarObjectKey: nil, avatarURL: nil,
            description: "Bienvenidos al grupo oficial de 67 Mall 🛍️ Novedades, ofertas y soporte.",
            announcement: "📢 Horario de atención: lunes a sábado 9:00–21:00. Envíos gratis en pedidos mayores a $499 MXN hasta el domingo 23.",
            announcementMeta: "67 Administración · 18 nov 10:20",
            inviteLink: admin ? V4InviteLinkCode.displayURL(code: code, site: site) : nil,
            rulesCount: 4, isMuted: false,
            permissions: V4GroupPermissions(role: admin ? .admin : .member),
            pendingCount: admin ? 5 : 0,
            members: rows(viewerAdmin: admin)
        )
    }

    static var manage: V4GroupManageModel {
        V4GroupManageModel(
            roomID: "g67", name: "67 Mall Oficial", memberCount: 2318, avatarObjectKey: nil, avatarURL: nil, role: .admin,
            hasDescription: true, hasAnnouncement: true, rulesCount: 4,
            settings: GroupSettingsInfo(
                roomID: "g67", joinApprovalRequired: true, memberCanInvite: true, memberCanAddFriends: false,
                inviteRequiresApproval: true, memberCanContactAdmins: true, maxMembers: 5000
            ),
            inviteLinksSupported: true, inviteLinkSummary: "Caduca en 7 días",
            pendingRequests: 3, pendingApprovals: 2, adminCount: 3, mutedCount: 2, isBusy: false, errorMessage: nil
        )
    }

    static var requests: [V4GroupRequestItem] {
        func person(_ id: String, _ name: String, _ username: String) -> V4GroupMemberRowModel {
            V4GroupMemberRowModel.make(RoomMember(userID: id, username: username, nickname: name), role: .member, remark: nil, isMuted: false, currentUserID: "me")
        }
        return [
            V4GroupRequestItem(id: "r1", applicant: person("q-luis", "Luis Herrera", "525598761234"), message: "Hola, soy cliente de la tienda de Polanco.", time: "16:20", status: .pending),
            V4GroupRequestItem(id: "r2", applicant: person("q-gaby", "Gabriela Soto", "525577001122"), message: "Quiero recibir las ofertas de la semana 🙏", time: "15:02", status: .pending),
            V4GroupRequestItem(id: "r3", applicant: person("q-tomas", "Tomás", "525566009988"), message: nil, time: "Ayer", status: .pending),
        ]
    }

    static func link(_ id: String, expiresIn: TimeInterval?, maxUses: Int? = nil, used: Int, revoked: Bool = false) -> GroupInviteLink {
        GroupInviteLink(
            id: id, roomID: "g67", code: id == "l-current" ? code : String((id + code).prefix(22)),
            expiresAt: expiresIn.map { now.addingTimeInterval($0) }, maxUses: maxUses, usedCount: used,
            requireReview: false, revokedAt: revoked ? now : nil, createdAt: now
        )
    }

    static func row(_ link: GroupInviteLink) -> V4InviteLinkRowModel {
        V4InviteLinkRowModel(
            id: link.id, display: V4InviteLinkCode.displayURL(code: link.code, site: site),
            shareURL: V4InviteLinkCode.shareURL(code: link.code, site: site),
            state: V4InviteLinkState.derive(link, now: now),
            expiry: V4InviteLinkFormat.expiryText(link, now: now), usage: V4InviteLinkFormat.usageText(link),
            requireReview: link.requireReview
        )
    }

    @ViewBuilder
    static func invite(_ scene: V4GroupsScene.Scene) -> some View {
        let current = link("l-current", expiresIn: 7 * 86_400 - 60, used: 23)
        let others = [
            link("l-full", expiresIn: 86_400, maxUses: 10, used: 10),
            link("l-expired", expiresIn: -3600, used: 4),
            link("l-revoked", expiresIn: nil, used: 40, revoked: true),
        ]
        V4InviteLinksContent(
            groupName: "67 Mall Oficial", roomID: "g67", phase: .loaded,
            current: scene == .inviteEmpty ? nil : row(current),
            currentShareURL: scene == .inviteEmpty ? nil : V4InviteLinkCode.shareURL(code: code, site: site),
            others: scene == .inviteStates || scene == .inviteEmpty ? others.map(row) : [],
            draft: V4InviteLinkDraft(expiresInSeconds: 604_800, maxUses: nil, requireReview: false),
            joinApprovalRequired: false, canCreateMore: true, isCreating: false, busyLinkID: nil, errorMessage: nil,
            qrImage: QrImageCodec.makeQRCode(payload: V4InviteLinkCode.shareURL(code: code, site: site), sizePx: 360),
            showsQR: scene != .inviteStates,
            actions: .init(), avatars: V4GroupAvatars()
        )
    }

    static func joinPhase(_ scene: V4GroupsScene.Scene) -> V4GroupJoinByLinkController.Phase {
        func preview(_ status: GroupInviteLinkStatus = .active, review: Bool = false, member: Bool = false, banned: Bool = false, pending: Bool = false, name: String = "Ofertas Guadalajara", count: Int = 2318) -> GroupInviteLinkPreview {
            GroupInviteLinkPreview(
                code: code, status: status, requireReview: review,
                room: status == .active || status == .full ? .init(id: "g-join", name: name, memberCount: count) : nil,
                isMember: member, isBanned: banned, pendingReview: pending
            )
        }
        let p: GroupInviteLinkPreview
        switch scene {
        case .joinOk, .joinInput: p = preview()
        case .joinReview: p = preview(review: true, name: "Mayoristas 67 Mall", count: 512)
        case .joinPending: p = preview(review: true, pending: true, name: "Mayoristas 67 Mall", count: 512)
        case .joinMember: p = preview(member: true, name: "67 Mall Oficial")
        case .joinFull: p = preview(.full, name: "Sorteos Navidad 2026", count: 5000)
        case .joinExpired: p = preview(.expired)
        case .joinRevoked: p = preview(.revoked)
        case .joinBanned: p = preview(banned: true, name: "Reventa CDMX", count: 1890)
        case .joinNotFound: return .failed(.notFound)
        default: p = preview()
        }
        return .ready(p, V4InviteJoinState.from(preview: p))
    }
}
