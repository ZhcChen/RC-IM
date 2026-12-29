import ImageIO
import SwiftUI
import UniformTypeIdentifiers
import XCTest
@testable import RedCodeCore
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 群管理子页快照（011 T031 第 7 项，不启动 Simulator）：公告、群规则、管理员、禁言、操作日志、邀请审批、群邀请收件箱。
///
/// - 默认输出到临时目录，只校验能渲染、尺寸正确与几个关键像素；
/// - `V4_SYSTEM_SNAPSHOT_DIR=<目录>` 时输出到指定目录（`ios-group-<场景>-<变体>.png`），与原型截图并排对照。
///
/// 画的是真实页面部件（`V4GroupAnnouncementContent`、`V4GroupRulesContent`、`V4GroupAdminsContent`、`V4GroupMutesContent`、
/// `V4GroupLogsContent`、`V4GroupApprovalsContent`、`V4GroupInvitationsContent`、`V4GroupInvitationDetailContent`），
/// 模型由真实的纯逻辑（成员行、日志分类与分组、禁言说明、收件箱分区）生成。
@MainActor
final class V4GroupManageSnapshotTests: XCTestCase {
    static let size = CGSize(width: 390, height: 844)

    static var outputDirectory: URL {
        if let path = ProcessInfo.processInfo.environment["V4_SYSTEM_SNAPSHOT_DIR"], !path.isEmpty {
            return URL(fileURLWithPath: path, isDirectory: true)
        }
        return FileManager.default.temporaryDirectory.appendingPathComponent("v4-ios-group-manage", isDirectory: true)
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testRenderGroupManageSnapshots() throws {
        let directory = Self.outputDirectory
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        var rendered: [String] = []
        for variant in V4ChatSnapshotTests.variants {
            for scene in V4GroupManageScene.Scene.allCases {
                let image = try XCTUnwrap(Self.cgImage(scene, theme: variant.theme), "\(scene.rawValue) 渲染失败")
                XCTAssertEqual(CGFloat(image.width), Self.size.width * V4ChatSnapshotTests.scale)
                XCTAssertEqual(CGFloat(image.height), Self.size.height * V4ChatSnapshotTests.scale)
                let name = "ios-group-\(scene.rawValue)-\(variant.name).png"
                let url = directory.appendingPathComponent(name)
                let destination = try XCTUnwrap(CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil))
                CGImageDestinationAddImage(destination, image, nil)
                XCTAssertTrue(CGImageDestinationFinalize(destination), "写入 \(name) 失败")
                rendered.append(name)
            }
        }
        XCTAssertEqual(rendered.count, V4ChatSnapshotTests.variants.count * V4GroupManageScene.Scene.allCases.count)
    }

    /// 有数据 / 空态 / 编辑态画面不同；深色整体变暗。
    func testStatesDifferAndFollowDarkMode() throws {
        let light = V4Theme(isDark: false)
        func pixels(_ scene: V4GroupManageScene.Scene, _ theme: V4Theme = V4Theme(isDark: false)) throws -> V4TestPixels {
            try V4TestPixels(XCTUnwrap(Self.cgImage(scene, theme: theme, scale: 1)))
        }
        let region = CGRect(x: 0, y: 100, width: 390, height: 400)
        XCTAssertGreaterThan(try pixels(.announcement).differingPixels(from: pixels(.announcementEmpty), in: region), 500)
        XCTAssertGreaterThan(try pixels(.announcement).differingPixels(from: pixels(.announcementEdit), in: region), 500)
        XCTAssertGreaterThan(try pixels(.rules).differingPixels(from: pixels(.rulesEdit), in: region), 500)
        XCTAssertGreaterThan(try pixels(.logs).differingPixels(from: pixels(.logsEmpty), in: region), 500)
        XCTAssertGreaterThan(try pixels(.invitations).differingPixels(from: pixels(.invitationsError), in: region), 500)
        let dark = try pixels(.mutes, V4Theme(isDark: true))
        XCTAssertGreaterThan(try pixels(.mutes, light).luminance(x: 8, y: 300), 0.85)
        XCTAssertLessThan(dark.luminance(x: 8, y: 300), 0.15)
    }

    static func cgImage(_ scene: V4GroupManageScene.Scene, theme: V4Theme, scale: CGFloat = V4ChatSnapshotTests.scale) -> CGImage? {
        let view = V4GroupManageScene(scene: scene)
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

struct V4GroupManageScene: View {
    enum Scene: String, CaseIterable {
        case announcement
        case announcementEdit = "announcement-edit"
        case announcementEmpty = "announcement-empty"
        case rules
        case rulesEdit = "rules-edit"
        case rulesEmpty = "rules-empty"
        case admins
        case adminsAdd = "admins-add"
        case mutes
        case logs
        case logsEmpty = "logs-empty"
        case logsLoading = "logs-loading"
        case approvals
        case approvalsEmpty = "approvals-empty"
        case invitations
        case invitationsEmpty = "invitations-empty"
        case invitationsError = "invitations-error"
        case invitation
    }

    let scene: Scene
    @Environment(\.v4Theme) private var theme

    var body: some View {
        VStack(spacing: 0) {
            theme.surfaces.grouped.frame(height: V4GroupsSnapshotTests.statusBarHeight)
            content.frame(maxWidth: .infinity, maxHeight: .infinity)
        }
        .frame(width: V4GroupManageSnapshotTests.size.width, height: V4GroupManageSnapshotTests.size.height)
        .background(theme.surfaces.grouped)
    }

    @ViewBuilder
    private var content: some View {
        let data = V4GroupManageFixtures.self
        let avatars = V4GroupAvatars()
        switch scene {
        case .announcement, .announcementEdit, .announcementEmpty:
            V4GroupAnnouncementContent(
                model: scene == .announcementEmpty ? V4GroupAnnouncementModel(canEdit: true) : data.announcement,
                editing: scene == .announcementEdit, draft: .constant(data.announcement.text ?? ""),
                isSaving: false, errorMessage: nil, actions: .init(), avatars: avatars
            )
        case .rules, .rulesEdit, .rulesEmpty:
            V4GroupRulesContent(
                rules: scene == .rulesEmpty ? [] : data.rules, canManage: true, editing: scene == .rulesEdit,
                form: scene == .rulesEdit ? .edit("r2") : nil,
                formTitle: .constant(data.rules[1].title), formContent: .constant(data.rules[1].content),
                isSaving: false, errorMessage: nil, actions: .init()
            )
        case .admins, .adminsAdd:
            let rows = V4GroupsFixtures.rows(viewerAdmin: true)
            V4GroupAdminsContent(
                owner: rows.first { $0.role == .owner },
                admins: rows.filter { $0.role == .admin },
                candidates: rows.filter { $0.role == .member }.prefix(7).map { $0 },
                picking: scene == .adminsAdd, canAppoint: true, isSaving: false, errorMessage: nil,
                actions: .init(), avatars: avatars
            )
        case .mutes:
            let rows = V4GroupsFixtures.rows(viewerAdmin: true)
            V4GroupMutesContent(
                muteAll: false, canMute: true,
                muted: rows.filter(\.isMuted).map { V4GroupMuteItem(row: $0, detail: V4GroupMutePresentation.detail(data.mute(for: $0.userID))) },
                candidates: [], picking: false, isSaving: false, errorMessage: nil, actions: .init(), avatars: avatars
            )
        case .logs, .logsEmpty, .logsLoading:
            V4GroupLogsContent(
                items: scene == .logs ? data.logs : [], filter: .constant(.all),
                phase: scene == .logsLoading ? .loading : .loaded, hasMore: scene == .logs, isLoadingMore: false,
                errorMessage: nil, actions: .init()
            )
        case .approvals, .approvalsEmpty:
            V4GroupApprovalsContent(
                items: scene == .approvals ? data.approvals : [], filter: .constant(.pending), canReview: true,
                isLoading: false, isSaving: false, errorMessage: nil, actions: .init(), avatars: avatars
            )
        case .invitations, .invitationsEmpty, .invitationsError:
            V4GroupInvitationsContent(
                phase: scene == .invitationsError ? .failed("Revisa tu conexión a internet e inténtalo de nuevo.") : .loaded,
                items: scene == .invitations ? data.invitations : [], isSaving: false, errorMessage: nil,
                actions: .init(), avatars: avatars
            )
        case .invitation:
            V4GroupInvitationDetailContent(item: data.invitations.first, isSaving: false, errorMessage: nil, actions: .init(), avatars: avatars)
        }
    }
}

// MARK: - 示例数据（对应原型 `groups.js` 的 g67 / INV，文案用西语）

@MainActor
enum V4GroupManageFixtures {
    static let announcement = V4GroupAnnouncementModel(
        text: "📢 Horario de atención: lunes a sábado 9:00–21:00. Envíos gratis en pedidos mayores a $499 MXN hasta el domingo 23.",
        meta: "67 Administración · 18/11/26 10:20", authorID: "m-admin", authorName: "67 Administración", canEdit: true
    )

    static let rules: [V4GroupRuleItem] = [
        V4GroupRuleItem(id: "r1", title: "Respeto ante todo", content: "No se permiten insultos, acoso ni discriminación.", isActive: true),
        V4GroupRuleItem(id: "r2", title: "Sin spam ni publicidad", content: "Solo la administración puede publicar promociones.", isActive: true),
        V4GroupRuleItem(id: "r3", title: "Pedidos por privado", content: "Para dudas de pedidos escribe a soporte por mensaje directo.", isActive: true),
        V4GroupRuleItem(id: "r4", title: "Idioma", content: "Usa español en el grupo.", isActive: false),
    ]

    static func mute(for userID: String) -> GroupMute {
        GroupMute(
            id: "mute-\(userID)", roomID: "g67", userID: userID, mutedBy: "me",
            muteDurationHours: userID == "m-pedro" ? 24 : 0,
            mutedAt: V4ChatSnapshotData.at(20, 9, 30)
        )
    }

    static var logs: [V4GroupLogItem] {
        let names = Dictionary(uniqueKeysWithValues: V4GroupsFixtures.members.map { ($0.userID, $0.nickname ?? $0.username) })
        let raw: [GroupOperationLog] = [
            GroupOperationLog(id: "l1", roomID: "g67", operatorID: "me", targetUserID: "q-luis", operationType: "review_join_request", createdAt: V4ChatSnapshotData.at(20, 16, 22)),
            GroupOperationLog(id: "l2", roomID: "g67", operatorID: "m-laura", targetUserID: "m-pedro", operationType: "mute_user", createdAt: V4ChatSnapshotData.at(20, 11, 5)),
            GroupOperationLog(id: "l3", roomID: "g67", operatorID: "m-admin", operationType: "update_rule", createdAt: V4ChatSnapshotData.at(20, 9, 40)),
            GroupOperationLog(id: "l4", roomID: "g67", operatorID: "m-admin", targetUserID: "m-laura", operationType: "appoint_admin", createdAt: V4ChatSnapshotData.at(19, 18, 2)),
            GroupOperationLog(id: "l5", roomID: "g67", operatorID: "me", targetUserID: "m-diego", operationType: "remove_member", createdAt: V4ChatSnapshotData.at(19, 12, 30)),
            GroupOperationLog(id: "l6", roomID: "g67", operatorID: "m-admin", operationType: "update_group_settings", createdAt: V4ChatSnapshotData.at(18, 10, 0)),
        ]
        return raw.map { log in
            V4GroupLogPresentation.item(
                log, actorName: names[log.operatorID] ?? log.operatorID,
                targetName: { names[$0] ?? ($0 == "q-luis" ? "Luis Herrera" : $0) },
                calendar: V4ChatSnapshotData.calendar
            )
        }
    }

    static var approvals: [V4GroupApprovalItem] {
        [
            GroupInviteApproval(id: "a1", roomID: "g67", inviterID: "u-ana", inviterUsername: "525512349876", inviterNickname: "Ana López", inviteeID: "q-rosa", inviteeUsername: "525511223344", inviteeNickname: "Rosa Méndez", message: "Es mi hermana, también compra en la tienda.", status: .pending, createdAt: V4ChatSnapshotData.at(20, 14, 10)),
            GroupInviteApproval(id: "a2", roomID: "g67", inviterID: "u-sofia", inviterUsername: "525587654321", inviterNickname: "Sofía Hernández", inviteeID: "q-jorge", inviteeUsername: "525599887766", inviteeNickname: "Jorge Castillo", status: .pending, createdAt: V4ChatSnapshotData.at(20, 10, 2)),
            GroupInviteApproval(id: "a3", roomID: "g67", inviterID: "u-miguel", inviterUsername: "525566778899", inviterNickname: "miguel", inviteeID: "q-ivan", inviteeUsername: "525512121212", inviteeNickname: "Iván", status: .rejected, rejectReason: "Cuenta de publicidad", createdAt: V4ChatSnapshotData.at(19, 9, 15)),
        ].map { V4GroupApprovalItem($0, currentUserID: "me") }
    }

    static let invitations: [V4GroupInvitationItem] = [
        V4GroupInvitationItem(id: "i1", roomID: "g-gdl", roomName: "Ofertas Guadalajara", inviterName: "Ana López", message: "¡Únete! Aquí publican las mejores ofertas 🛍️", status: .pending, time: "20/11/26 15:40", expires: "27/11/26 15:40"),
        V4GroupInvitationItem(id: "i2", roomID: "g-mty", roomName: "Clientes Monterrey", inviterName: "Carlos Ruiz", message: nil, status: .pending, time: "19/11/26 12:05", expires: "26/11/26 12:05"),
        V4GroupInvitationItem(id: "i3", roomID: "g-vip", roomName: "VIP Clientes Monterrey", inviterName: "miguel", message: nil, status: .accepted, time: "08/11/26 12:40", expires: nil),
        V4GroupInvitationItem(id: "i4", roomID: "g-promo", roomName: "Grupo Promos", inviterName: "beto", message: "Únete!!", status: .declined, time: "02/11/26 08:02", expires: nil),
    ]
}

// MARK: - 纯逻辑

@MainActor
final class V4GroupManageModelTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    func testLogKindMapsOperationsToPrototypeCategories() {
        XCTAssertEqual(V4GroupLogKind.of("review_join_request").category, .member)
        XCTAssertEqual(V4GroupLogKind.of("add_members").category, .member)
        XCTAssertEqual(V4GroupLogKind.of("remove_member").tint, .red)
        XCTAssertEqual(V4GroupLogKind.of("appoint_admin").category, .admin)
        XCTAssertEqual(V4GroupLogKind.of("transfer_group_owner").icon, "crown")
        XCTAssertEqual(V4GroupLogKind.of("enable_global_mute").category, .admin)
        XCTAssertEqual(V4GroupLogKind.of("delete_rule").category, .settings)
        XCTAssertEqual(V4GroupLogKind.of("update_group_settings").category, .settings)
        XCTAssertEqual(V4GroupLogKind.of("something_new").category, .settings, "未知类型归设置")
    }

    func testLogDaysGroupByDateAndFilter() {
        let items = V4GroupManageFixtures.logs
        let all = V4GroupLogPresentation.days(items, filter: .all)
        XCTAssertEqual(all.count, 3)
        XCTAssertEqual(all.map { $0.items.count }, [3, 2, 1])
        XCTAssertEqual(all.flatMap(\.items).map(\.id), ["l1", "l2", "l3", "l4", "l5", "l6"], "保持服务端顺序")
        let admin = V4GroupLogPresentation.days(items, filter: .admin)
        XCTAssertEqual(admin.flatMap(\.items).map(\.id), ["l2", "l4"])
        XCTAssertEqual(V4GroupLogPresentation.days(items, filter: .member).flatMap(\.items).map(\.id), ["l1", "l5"])
        XCTAssertTrue(V4GroupLogPresentation.days([], filter: .all).isEmpty)
    }

    func testLogItemTextAndTarget() {
        let log = GroupOperationLog(id: "x", roomID: "g", operatorID: "a", targetUserID: "b", operationType: "mute_user")
        let item = V4GroupLogPresentation.item(log, actorName: "Ana", targetName: { $0 == "b" ? "Beto" : $0 })
        XCTAssertEqual(item.text, RedCodeL10n.string("group_log_mute"))
        XCTAssertEqual(item.note, RedCodeL10n.format("group_log_target", "Beto"))
        XCTAssertNil(item.day)
        XCTAssertEqual(item.time, "")
        let unknown = V4GroupLogPresentation.item(
            GroupOperationLog(id: "y", roomID: "g", operatorID: "a", operationType: "foo"), actorName: "Ana", targetName: { $0 }
        )
        XCTAssertEqual(unknown.text, RedCodeL10n.format("group_operation_unknown", "foo"))
        XCTAssertNil(unknown.note)
        XCTAssertEqual(V4GroupLogPresentation.days([item], filter: .all).first?.title, RedCodeL10n.string("v4_gm_logs_undated"))
    }

    func testMuteDetail() {
        let start = Date(timeIntervalSince1970: 1_800_000_000)
        let timed = GroupMute(id: "1", roomID: "g", userID: "u", mutedBy: "m", reason: "  spam ", muteDurationHours: 24, mutedAt: start)
        let detail = V4GroupMutePresentation.detail(timed)
        XCTAssertEqual(detail, "spam · " + RedCodeL10n.format("group_mute_until", groupTimeText(start.addingTimeInterval(86_400))))
        let noStart = GroupMute(id: "3", roomID: "g", userID: "u", mutedBy: "m", muteDurationHours: 2)
        XCTAssertEqual(V4GroupMutePresentation.detail(noStart), RedCodeL10n.format("group_mute_hours", 2))
        let forever = GroupMute(id: "2", roomID: "g", userID: "u", mutedBy: "m", muteDurationHours: 0)
        XCTAssertEqual(V4GroupMutePresentation.detail(forever), RedCodeL10n.string("v4_gm_mute_forever_detail"))
    }

    func testRuleRules() {
        XCTAssertFalse(V4GroupRuleRules.canSubmit(title: " ", content: "x", isSaving: false))
        XCTAssertFalse(V4GroupRuleRules.canSubmit(title: "a", content: "\n", isSaving: false))
        XCTAssertFalse(V4GroupRuleRules.canSubmit(title: "a", content: "b", isSaving: true))
        XCTAssertTrue(V4GroupRuleRules.canSubmit(title: "a", content: "b", isSaving: false))
        XCTAssertFalse(V4GroupRuleRules.canMoveUp(index: 0))
        XCTAssertTrue(V4GroupRuleRules.canMoveUp(index: 1))
        XCTAssertTrue(V4GroupRuleRules.canMoveDown(index: 0, count: 2))
        XCTAssertFalse(V4GroupRuleRules.canMoveDown(index: 1, count: 2))
    }

    func testApprovalItemKeepsRejectReasonOnlyWhenRejected() {
        let pending = V4GroupApprovalItem(
            GroupInviteApproval(id: "a", roomID: "g", inviterID: "i", inviterNickname: "Ana", inviteeID: "x", inviteeUsername: "52551", message: "  ", rejectReason: "no"),
            currentUserID: "me"
        )
        XCTAssertNil(pending.rejectReason)
        XCTAssertNil(pending.message, "空白留言不显示")
        XCTAssertEqual(pending.inviterName, "Ana")
        XCTAssertEqual(pending.invitee.handle, GroupPolicy.accountLine(username: "52551"))
        let rejected = V4GroupApprovalItem(
            GroupInviteApproval(id: "b", roomID: "g", inviterID: "i", inviteeID: "x", status: .rejected, rejectReason: " Spam "),
            currentUserID: "me"
        )
        XCTAssertEqual(rejected.rejectReason, "Spam")
        XCTAssertEqual(V4GroupApprovalFilter.allCases.map(\.rawValue), ["pending", "approved", "rejected", "all"], "与 v3 查询参数一致")
    }

    func testInvitationPhaseAndSections() {
        XCTAssertEqual(V4GroupInvitationsPhase.resolve(isLoading: true, error: nil, isEmpty: true), .loading)
        XCTAssertEqual(V4GroupInvitationsPhase.resolve(isLoading: false, error: "x", isEmpty: true), .failed("x"))
        XCTAssertEqual(V4GroupInvitationsPhase.resolve(isLoading: true, error: "x", isEmpty: false), .loaded, "有数据时不整页切走")
        XCTAssertEqual(V4GroupInvitationsPhase.resolve(isLoading: false, error: nil, isEmpty: true), .loaded)
        XCTAssertEqual(V4GroupLogsPhase.resolve(isLoading: false, error: "e", isEmpty: true), .failed("e"))
        let split = V4GroupInvitationSections.split(V4GroupManageFixtures.invitations)
        XCTAssertEqual(split.pending.map(\.id), ["i1", "i2"])
        XCTAssertEqual(split.done.map(\.id), ["i3", "i4"])
        XCTAssertEqual(V4GroupManageFixtures.invitations[0].tagKind, .owner)
        XCTAssertEqual(V4GroupManageFixtures.invitations[2].tagKind, .admin)
        XCTAssertEqual(V4GroupManageFixtures.invitations[3].tagKind, .plain)
        let mapped = V4GroupInvitationItem(GroupInvitation(id: "z", roomID: "room-1", roomName: " ", inviterID: "u-1", inviteeID: "me", message: ""))
        XCTAssertEqual(mapped.roomName, "room-1", "无群名回落群 ID")
        XCTAssertEqual(mapped.inviterName, "u-1")
        XCTAssertNil(mapped.message)
    }
}
