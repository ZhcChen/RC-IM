import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 群组模块（011 T029）纯逻辑与控制器单测：邀请码解析、链接状态推导与展示、设置校验、错误码映射、
/// 加群页状态、权限可见性矩阵、成员排序与备注优先、40305 降级、旧服务端 404/405 降级。
@MainActor
final class V4GroupsModelTests: XCTestCase {
    nonisolated static let code = "Qm3n0b2tV1x7Yc9KpL4s_w"
    let now = Date(timeIntervalSince1970: 1_800_000_000)

    override func setUp() async throws {
        RedCodeL10n.override = nil
        V4InviteLinkSupport.reset()
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
        V4InviteLinkSupport.reset()
    }

    func link(
        id: String = "l1", expiresIn: TimeInterval? = nil, maxUses: Int? = nil, used: Int = 0,
        revoked: Bool = false, status: GroupInviteLinkStatus = .active, createdAgo: TimeInterval = 0
    ) -> GroupInviteLink {
        GroupInviteLink(
            id: id, roomID: "room-1", code: Self.code, expiresAt: expiresIn.map { now.addingTimeInterval($0) },
            maxUses: maxUses, usedCount: used, revokedAt: revoked ? now : nil,
            createdAt: now.addingTimeInterval(-createdAgo), status: status
        )
    }

    // MARK: 邀请码

    func testInviteCodeParsing() {
        XCTAssertTrue(V4InviteLinkCode.isValid(Self.code))
        XCTAssertFalse(V4InviteLinkCode.isValid(String(Self.code.dropLast())))
        XCTAssertFalse(V4InviteLinkCode.isValid("Qm3n0b2tV1x7Yc9KpL4s_ñ"))
        XCTAssertEqual(V4InviteLinkCode.code(from: "  \(Self.code) "), Self.code)
        XCTAssertEqual(V4InviteLinkCode.code(from: "https://im.example.com/g/\(Self.code)"), Self.code)
        XCTAssertEqual(V4InviteLinkCode.code(from: "im.example.com/g/\(Self.code)?utm=1"), Self.code)
        XCTAssertEqual(V4InviteLinkCode.code(from: "Únete: https://x.mx/G/\(Self.code)".components(separatedBy: " ").last!), Self.code)
        XCTAssertNil(V4InviteLinkCode.code(from: "https://x.mx/g/\(Self.code)/extra"))
        XCTAssertNil(V4InviteLinkCode.code(from: "https://x.mx/u/\(Self.code)"))
        XCTAssertNil(V4InviteLinkCode.code(from: "https://x.mx/g/short"))
        XCTAssertNil(V4InviteLinkCode.code(from: "8f14e45f-ceea-467a-9575-1f1bf0a4c8a1"))
        XCTAssertNil(V4InviteLinkCode.code(from: ""))
    }

    func testShareAndDisplayURL() {
        let site = URL(string: "https://im.example.com:8443")
        XCTAssertEqual(V4InviteLinkCode.shareURL(code: Self.code, site: site), "https://im.example.com:8443/g/\(Self.code)")
        XCTAssertEqual(V4InviteLinkCode.shareURL(code: Self.code, site: URL(string: "https://a.mx/")), "https://a.mx/g/\(Self.code)")
        XCTAssertEqual(V4InviteLinkCode.displayURL(code: Self.code, site: site), "im.example.com:8443/g/\(Self.code)")
        XCTAssertEqual(V4InviteLinkCode.shareURL(code: Self.code, site: nil), Self.code)
        // 分享链接能被自己解析回来。
        XCTAssertEqual(V4InviteLinkCode.code(from: V4InviteLinkCode.shareURL(code: Self.code, site: site)), Self.code)
    }

    func testQrParserRecognizesInviteLink() {
        XCTAssertEqual(QrContentParser.parse("https://www.imchatly.com/g/\(Self.code)"), .group(code: Self.code))
        XCTAssertEqual(QrContentParser.parse("https://a.imchatly.com/g/\(Self.code)"), .group(code: Self.code))
        XCTAssertEqual(QrContentParser.parse("WWW.IMCHATLY.COM/g/\(Self.code)"), .group(code: Self.code))
        XCTAssertEqual(QrContentParser.parse("https://www.imchatly.com/x/\(Self.code)"), .unknown)
        // 非官方站点的同形路径不进加群页。
        XCTAssertEqual(QrContentParser.parse("https://im.example.com/g/\(Self.code)"), .unknown)
        XCTAssertEqual(QrContentParser.parse("https://imchatly.com.evil.mx/g/\(Self.code)"), .unknown)
    }

    /// 分享站点固定为 `www.imchatly.com`（契约 2026-11-20），扫码 / 消息链接只认两个官方主机，粘贴入口仍宽松。
    func testInviteLinkSiteConstants() {
        XCTAssertEqual(GroupInviteLinkSite.shareSiteURL?.absoluteString, "https://www.imchatly.com")
        XCTAssertEqual(GroupInviteLinkSite.recognizedHosts, ["www.imchatly.com", "a.imchatly.com"])
        let client = RoomAPIClient(environment: .simulatorDevelopment())
        XCTAssertEqual(client.inviteLinkSiteURL?.absoluteString, "https://www.imchatly.com")
        XCTAssertEqual(
            V4InviteLinkCode.shareURL(code: Self.code, site: client.inviteLinkSiteURL),
            "https://www.imchatly.com/g/\(Self.code)"
        )
        XCTAssertEqual(V4InviteLinkCode.code(fromRecognizedLink: "https://a.imchatly.com/g/\(Self.code)?s=1"), Self.code)
        XCTAssertEqual(V4InviteLinkCode.code(fromRecognizedLink: "http://www.imchatly.com./g/\(Self.code)"), Self.code)
        XCTAssertNil(V4InviteLinkCode.code(fromRecognizedLink: "https://b.imchatly.com/g/\(Self.code)"))
        XCTAssertNil(V4InviteLinkCode.code(fromRecognizedLink: "ftp://www.imchatly.com/g/\(Self.code)"))
        XCTAssertNil(V4InviteLinkCode.code(fromRecognizedLink: Self.code))
        XCTAssertNil(V4InviteLinkCode.code(fromRecognizedLink: "https://www.imchatly.com/g/short"))
        // 主动粘贴：任意站点仍可识别。
        XCTAssertEqual(V4InviteLinkCode.code(from: "https://im.example.com/g/\(Self.code)"), Self.code)
    }

    // MARK: 状态推导与展示

    func testStateDerivation() {
        XCTAssertEqual(V4InviteLinkState.derive(link(), now: now), .active)
        XCTAssertEqual(V4InviteLinkState.derive(link(expiresIn: -1), now: now), .expired)
        XCTAssertEqual(V4InviteLinkState.derive(link(maxUses: 3, used: 3), now: now), .full)
        XCTAssertEqual(V4InviteLinkState.derive(link(revoked: true), now: now), .revoked)
        XCTAssertEqual(V4InviteLinkState.derive(link(status: .expired), now: now), .expired)
        XCTAssertEqual(V4InviteLinkState.derive(link(status: .full), now: now), .full)
        XCTAssertEqual(V4InviteLinkState.derive(link(status: .unknown("weird")), now: now), .revoked)
        // 优先级：群已解散 > 已撤销 > 已过期 > 满员。
        XCTAssertEqual(V4InviteLinkState.derive(link(expiresIn: -1, maxUses: 1, used: 1, revoked: true, status: .dissolved), now: now), .dissolved)
        XCTAssertEqual(V4InviteLinkState.derive(link(expiresIn: -1, maxUses: 1, used: 1, revoked: true), now: now), .revoked)
        XCTAssertEqual(V4InviteLinkState.derive(link(expiresIn: -1, maxUses: 1, used: 1), now: now), .expired)
        // 服务端说有效，但页面停留期间已过期 / 用满：按字段重算。
        XCTAssertEqual(V4InviteLinkState.derive(link(expiresIn: -5, status: .active), now: now), .expired)
        XCTAssertTrue(V4InviteLinkState.active.isUsable)
        XCTAssertFalse(V4InviteLinkState.full.isUsable)
    }

    func testStateAndFormatTextsLocalized() {
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for state in V4InviteLinkState.allCases {
                let text = RedCodeL10n.string(state.titleKey)
                XCTAssertFalse(text.isEmpty || text == state.titleKey, "\(language) \(state)")
            }
        }
        RedCodeL10n.override = .english
        XCTAssertEqual(V4InviteLinkFormat.expiryText(link(), now: now), "Never expires")
        XCTAssertEqual(V4InviteLinkFormat.expiryText(link(expiresIn: 90), now: now), "Expires in 2 min")
        XCTAssertEqual(V4InviteLinkFormat.expiryText(link(expiresIn: 5 * 3600), now: now), "Expires in 5 h")
        XCTAssertEqual(V4InviteLinkFormat.expiryText(link(expiresIn: 6.5 * 86_400), now: now), "Expires in 7 days")
        XCTAssertEqual(V4InviteLinkFormat.expiryText(link(expiresIn: -1), now: now), "Expired")
        XCTAssertEqual(V4InviteLinkFormat.usageText(link(used: 23)), "23 joined")
        XCTAssertEqual(V4InviteLinkFormat.usageText(link(maxUses: 10, used: 2)), "2/10 joined")
    }

    // MARK: 设置校验

    func testDraftValidationRanges() {
        XCTAssertNil(V4InviteLinkDraft(expiresInSeconds: nil, maxUses: nil).validate())
        XCTAssertNil(V4InviteLinkDraft(expiresInSeconds: 60, maxUses: 1).validate())
        XCTAssertNil(V4InviteLinkDraft(expiresInSeconds: 31_536_000, maxUses: 100_000).validate())
        XCTAssertEqual(V4InviteLinkDraft(expiresInSeconds: 59).validate(), .expiryOutOfRange)
        XCTAssertEqual(V4InviteLinkDraft(expiresInSeconds: 31_536_001).validate(), .expiryOutOfRange)
        XCTAssertEqual(V4InviteLinkDraft(maxUses: 0).validate(), .maxUsesOutOfRange)
        XCTAssertEqual(V4InviteLinkDraft(maxUses: 100_001).validate(), .maxUsesOutOfRange)
        for option in V4InviteExpiryOption.allCases {
            XCTAssertNil(V4InviteLinkDraft(expiresInSeconds: option.seconds).validate(), "\(option)")
        }
        for preset in V4InviteLinkDraft.maxUsesPresets {
            XCTAssertNil(V4InviteLinkDraft(maxUses: preset).validate())
        }
    }

    func testParseCustomMaxUses() {
        XCTAssertEqual(try V4InviteLinkDraft.parseMaxUses("").get(), nil)
        XCTAssertEqual(try V4InviteLinkDraft.parseMaxUses(" 50 ").get(), 50)
        XCTAssertEqual(V4InviteLinkDraft.parseMaxUses("abc"), .failure(.maxUsesNotNumber))
        XCTAssertEqual(V4InviteLinkDraft.parseMaxUses("١٢"), .failure(.maxUsesNotNumber))
        XCTAssertEqual(V4InviteLinkDraft.parseMaxUses("0"), .failure(.maxUsesOutOfRange))
        XCTAssertEqual(V4InviteLinkDraft.parseMaxUses("100001"), .failure(.maxUsesOutOfRange))
    }

    func testRequestEncodingOmitsUnlimited() throws {
        let unlimited = try JSONSerialization.jsonObject(with: JSONEncoder().encode(V4InviteLinkDraft(expiresInSeconds: nil, maxUses: nil, requireReview: true).request)) as? [String: Any]
        XCTAssertEqual(unlimited?.keys.sorted(), ["require_review"])
        let limited = try JSONSerialization.jsonObject(with: JSONEncoder().encode(V4InviteLinkDraft(expiresInSeconds: 3600, maxUses: 10).request)) as? [String: Any]
        XCTAssertEqual(limited?["expires_in_seconds"] as? Int, 3600)
        XCTAssertEqual(limited?["max_uses"] as? Int, 10)
        XCTAssertEqual(limited?["require_review"] as? Bool, false)
    }

    func testDraftSeededFromLink() {
        let week = link(expiresIn: 7 * 86_400 - 100, maxUses: 10, createdAgo: 100)
        XCTAssertEqual(V4InviteLinkDraft(link: week), V4InviteLinkDraft(expiresInSeconds: 604_800, maxUses: 10, requireReview: false))
        XCTAssertEqual(V4InviteExpiryOption.closest(to: link()), .never)
    }

    // MARK: 错误码映射

    func testJoinErrorClassification() {
        func http(_ status: Int, _ code: Int?) -> NetworkFailure { .http(statusCode: status, message: "x", serverCode: code) }
        XCTAssertEqual(V4InviteJoinError.classify(http(409, 40903)), .alreadyMember)
        XCTAssertEqual(V4InviteJoinError.classify(http(403, 40304)), .banned)
        XCTAssertEqual(V4InviteJoinError.classify(http(410, 41001)), .expired)
        XCTAssertEqual(V4InviteJoinError.classify(http(410, 41002)), .full)
        XCTAssertEqual(V4InviteJoinError.classify(http(410, 41003)), .revoked)
        XCTAssertEqual(V4InviteJoinError.classify(http(410, 41004)), .dissolved)
        XCTAssertEqual(V4InviteJoinError.classify(http(400, 42201)), .groupFull)
        XCTAssertEqual(V4InviteJoinError.classify(http(404, 40401)), .notFound)
        XCTAssertEqual(V4InviteJoinError.classify(http(404, nil)), .unsupported)
        XCTAssertEqual(V4InviteJoinError.classify(http(405, nil)), .unsupported)
        XCTAssertEqual(V4InviteJoinError.classify(NetworkFailure(kind: .offline, message: "")), .offline)
        XCTAssertEqual(V4InviteJoinError.classify(NetworkFailure(kind: .timeout, message: "")), .timeout)
        XCTAssertEqual(V4InviteJoinError.classify(http(503, nil)), .server)
        XCTAssertEqual(V4InviteJoinError.alreadyMember.joinState, .member)
        XCTAssertEqual(V4InviteJoinError.full.joinState, .full)
        XCTAssertNil(V4InviteJoinError.offline.joinState)
    }

    func testJoinErrorMessagesLocalizedInAllLanguages() {
        let errors: [V4InviteJoinError] = [.alreadyMember, .banned, .expired, .full, .revoked, .dissolved, .groupFull, .notFound, .unsupported, .offline, .timeout, .server]
        let states: [V4InviteJoinState] = [.canJoin, .needsReview, .pendingReview, .approved, .member, .banned, .expired, .full, .revoked, .dissolved, .groupFull]
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for error in errors {
                XCTAssertFalse(error.message.isEmpty || error.message.hasPrefix("v4_groups_"), "\(language) \(error)")
            }
            for state in states {
                for key in [state.titleKey, state.textKey, state.buttonKey] {
                    let text = RedCodeL10n.string(key)
                    XCTAssertFalse(text.isEmpty || text == key, "\(language) \(key)")
                }
            }
        }
        // 中文服务端文案不会直接露给西语界面。
        RedCodeL10n.override = .spanish
        XCTAssertFalse(V4InviteJoinError.expired.message.contains("邀请"))
    }

    // MARK: 加群页状态

    func preview(
        status: GroupInviteLinkStatus = .active, review: Bool = false, member: Bool = false,
        banned: Bool = false, pending: Bool = false
    ) -> GroupInviteLinkPreview {
        GroupInviteLinkPreview(
            code: Self.code, status: status, requireReview: review,
            room: status == .active || status == .full ? .init(id: "room-1", name: "Ofertas", memberCount: 12) : nil,
            isMember: member, isBanned: banned, pendingReview: pending
        )
    }

    func testJoinStateFromPreview() {
        XCTAssertEqual(V4InviteJoinState.from(preview: preview()), .canJoin)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(review: true)), .needsReview)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(review: true, pending: true)), .pendingReview)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(review: true), approvedRequest: true), .approved)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .expired)), .expired)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .full)), .full)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .revoked)), .revoked)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .dissolved)), .dissolved)
        // 已在群内 / 封禁优先于链接状态。
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .expired, member: true)), .member)
        XCTAssertEqual(V4InviteJoinState.from(preview: preview(status: .full, banned: true)), .banned)
        XCTAssertEqual(V4InviteJoinState.canJoin.action, .join)
        XCTAssertEqual(V4InviteJoinState.needsReview.action, .apply)
        XCTAssertEqual(V4InviteJoinState.approved.action, .joinApproved)
        XCTAssertEqual(V4InviteJoinState.member.action, .openChat)
        for state: V4InviteJoinState in [.pendingReview, .banned, .expired, .full, .revoked, .dissolved, .groupFull] {
            XCTAssertEqual(state.action, .none, "\(state)")
        }
        XCTAssertFalse(V4InviteJoinState.revoked.showsRoom)
        XCTAssertTrue(V4InviteJoinState.full.showsRoom)
    }

    // MARK: 权限可见性矩阵

    func testPermissionMatrix() {
        let owner = V4GroupPermissions(role: .owner)
        let admin = V4GroupPermissions(role: .admin)
        let member = V4GroupPermissions(role: .member)
        let inviter = V4GroupPermissions(role: .member, memberCanInvite: true)
        let unknown = V4GroupPermissions(role: .unknown, memberCanInvite: true)

        XCTAssertEqual([owner, admin, member, inviter, unknown].map(\.canManage), [true, true, false, false, false])
        XCTAssertEqual([owner, admin, member, inviter, unknown].map(\.canAddMembers), [true, true, false, true, false])
        XCTAssertEqual([owner, admin, member, inviter].map(\.canManageInviteLinks), [true, true, false, false])
        XCTAssertEqual([owner, admin, member].map(\.canReviewRequests), [true, true, false])
        XCTAssertEqual([owner, admin, member].map(\.canAppointAdmins), [true, false, false])
        XCTAssertEqual([owner, admin, member].map(\.canTransfer), [true, false, false])
        XCTAssertEqual([owner, admin, member].map(\.canDissolve), [true, false, false])
        XCTAssertEqual([owner, admin, member].map(\.canLeave), [false, true, true])
        // 旧服务端没有邀请链接接口：群主也不显示。
        XCTAssertFalse(V4GroupPermissions(role: .owner, inviteLinksSupported: false).canManageInviteLinks)

        XCTAssertEqual(owner.memberActions(targetRole: .member, isSelf: false, isMuted: false), [.setAdmin, .mute, .remove, .ban])
        XCTAssertEqual(owner.memberActions(targetRole: .member, isSelf: false, isMuted: true), [.setAdmin, .unmute, .remove, .ban])
        XCTAssertEqual(owner.memberActions(targetRole: .admin, isSelf: false, isMuted: false), [.unsetAdmin, .remove])
        XCTAssertEqual(owner.memberActions(targetRole: .owner, isSelf: true, isMuted: false), [])
        XCTAssertEqual(admin.memberActions(targetRole: .member, isSelf: false, isMuted: false), [.mute, .remove, .ban])
        XCTAssertEqual(admin.memberActions(targetRole: .admin, isSelf: false, isMuted: false), [])
        XCTAssertEqual(admin.memberActions(targetRole: .owner, isSelf: false, isMuted: false), [])
        XCTAssertEqual(admin.memberActions(targetRole: .admin, isSelf: true, isMuted: false), [])
        XCTAssertEqual(member.memberActions(targetRole: .member, isSelf: false, isMuted: false), [])
        XCTAssertEqual(unknown.memberActions(targetRole: .member, isSelf: false, isMuted: false), [])
    }

    func testPermissionsFromPolicy() {
        let ownerPolicy = GroupPolicy(currentUserID: "me", ownerID: "me")
        XCTAssertEqual(V4GroupPermissions(policy: ownerPolicy, inviteLinksSupported: true).role, .owner)
        let adminPolicy = GroupPolicy(currentUserID: "me", ownerID: "o", adminIDs: ["me"])
        XCTAssertEqual(V4GroupPermissions(policy: adminPolicy, inviteLinksSupported: true).role, .admin)
        let memberPolicy = GroupPolicy(currentUserID: "me", ownerID: "o", memberRole: "member", memberCanInvite: true)
        XCTAssertTrue(V4GroupPermissions(policy: memberPolicy, inviteLinksSupported: true).canAddMembers)
        XCTAssertEqual(V4GroupPermissions(policy: GroupPolicy(currentUserID: "me", ownerID: "o"), inviteLinksSupported: true).role, .unknown)
    }

    // MARK: 成员排序、备注优先、40305

    func testMemberRowsSortingAndRemarks() {
        let members = [
            RoomMember(userID: "z", username: "525500000001", nickname: "Zoe"),
            RoomMember(userID: "me", username: "525500000002", nickname: "Yo"),
            RoomMember(userID: "a2", username: "525500000003", nickname: "Laura", role: "admin"),
            RoomMember(userID: "o", username: "525500000004", nickname: "Owner", role: "owner"),
            RoomMember(userID: "b", username: "525500000005", nickname: "ana"),
            RoomMember(userID: "c", username: "525500000006", nickname: "Carlos"),
        ]
        let policy = GroupPolicy(currentUserID: "me", ownerID: "o", adminIDs: ["a2", "c"], memberRole: "member")
        let rows = V4GroupMemberRowModel.rows(
            members: members, policy: policy, remarks: ["b": "VIP · CDMX", "z": "  "], mutedUserIDs: ["z"]
        )
        XCTAssertEqual(rows.map(\.userID), ["o", "c", "a2", "me", "b", "z"])
        XCTAssertEqual(rows.first { $0.userID == "c" }?.role, .admin, "管理员名单优先于成员列表角色")
        let ana = rows.first { $0.userID == "b" }
        XCTAssertEqual(ana?.title, "VIP · CDMX")
        XCTAssertEqual(ana?.originalName, "ana")
        XCTAssertEqual(ana?.handle, "@525500000005")
        let zoe = rows.first { $0.userID == "z" }
        XCTAssertEqual(zoe?.title, "Zoe", "空白备注不生效")
        XCTAssertNil(zoe?.originalName)
        XCTAssertEqual(zoe?.isMuted, true)
        XCTAssertEqual(rows.first { $0.userID == "me" }?.isSelf, true)
    }

    func testMemberProfileRestrictedDegrades() {
        // 40305 开关命中时服务端把 username 置空：不显示 @账号，没有昵称时用占位名而不是空串。
        RedCodeL10n.override = .english
        let restricted = V4GroupMemberRowModel.make(
            RoomMember(userID: "u-12345678abcd", username: "", nickname: nil), role: .member, remark: nil, isMuted: false, currentUserID: "me"
        )
        XCTAssertNil(restricted.handle)
        XCTAssertEqual(restricted.title, GroupPolicy.memberPlaceholderName(userID: "u-12345678abcd"))
        let nick = V4GroupMemberRowModel.make(RoomMember(userID: "u2", username: "", nickname: "Pedro"), role: .member, remark: nil, isMuted: false, currentUserID: "me")
        XCTAssertEqual(nick.title, "Pedro")
        XCTAssertNil(nick.handle)
        // 普通成员点同群普通成员（非好友）：受限提示；点群主可直接联系。
        let members = [
            RoomMember(userID: "me", username: "", nickname: "Yo", role: "member"),
            RoomMember(userID: "u2", username: "", nickname: "Pedro", role: "member"),
            RoomMember(userID: "o", username: "52", nickname: "Owner", role: "owner"),
        ]
        let policy = GroupPolicy(currentUserID: "me", ownerID: "o", memberRole: "member", memberCanContactAdmins: true)
        XCTAssertEqual(policy.memberTapAction(userID: "u2", members: members, profileAdminOnly: true, friendIDs: []), .restricted)
        XCTAssertEqual(policy.memberTapAction(userID: "u2", members: members, profileAdminOnly: true, friendIDs: ["u2"]), .none)
        if case .contact = policy.memberTapAction(userID: "o", members: members, profileAdminOnly: true, friendIDs: []) {} else {
            XCTFail("应可联系群主")
        }
        // 成员搜索：备注 / 原昵称 / 账号，去重音、可带 @。
        let rows = [
            V4GroupMemberRowModel.make(RoomMember(userID: "a", username: "525511", nickname: "Ana López"), role: .member, remark: "Clienta", isMuted: false, currentUserID: "me"),
            nick,
        ]
        XCTAssertEqual(V4GroupProfileContent.filter(rows, query: "lopez").map(\.userID), ["a"])
        XCTAssertEqual(V4GroupProfileContent.filter(rows, query: "@5255").map(\.userID), ["a"])
        XCTAssertEqual(V4GroupProfileContent.filter(rows, query: "client").map(\.userID), ["a"])
        XCTAssertEqual(V4GroupProfileContent.filter(rows, query: "").count, 2)
    }

    // MARK: 我的群组 / 建群

    func testGroupListItemsMergeAndOwner() {
        let groups = [
            GroupSummary(roomID: "g1", name: "Ventas", ownerID: "me", memberCount: 0),
            GroupSummary(roomID: "g2", name: "Álamo", ownerID: "x", memberCount: 5),
        ]
        let directory = [GroupDirectoryEntry(roomID: "g1", name: "Ventas", memberCount: 42), GroupDirectoryEntry(roomID: "g3", name: "Beta", memberCount: 0)]
        let items = V4GroupListItem.items(groups: groups, directory: directory, currentUserID: "me")
        XCTAssertEqual(items.map(\.roomID), ["g2", "g3", "g1"])
        XCTAssertEqual(items.first { $0.roomID == "g1" }?.memberCount, 42)
        XCTAssertEqual(items.first { $0.roomID == "g1" }?.isOwner, true)
        XCTAssertNil(items.first { $0.roomID == "g3" }?.memberCount)
        XCTAssertEqual(V4GroupListItem.filter(items, query: "alamo").map(\.roomID), ["g2"])
        XCTAssertFalse(V4GroupListItem.items(groups: groups, directory: [], currentUserID: "").contains(where: \.isOwner))
    }

    func testCreateGroupRules() {
        XCTAssertEqual(V4CreateGroupRules.validate(name: "  ", memberCount: 2), .emptyName)
        XCTAssertEqual(V4CreateGroupRules.validate(name: String(repeating: "a", count: 65), memberCount: 2), .nameTooLong)
        XCTAssertEqual(V4CreateGroupRules.validate(name: "Equipo", memberCount: 0), .noMembers)
        XCTAssertNil(V4CreateGroupRules.validate(name: String(repeating: "a", count: 64), memberCount: 1))
    }

    // MARK: 解码

    func testDecodesServerPayloads() throws {
        let listJSON = """
        {"links":[{"id":"l1","room_id":"r","code":"\(Self.code)","created_by":null,"expires_at":"2026-11-27T10:00:00.123Z",
        "max_uses":null,"used_count":23,"require_review":true,"revoked_at":null,"created_at":"2026-11-20T10:00:00Z","status":"active"},
        {"id":"l0","room_id":"r","code":"\(Self.code)","used_count":"2","max_uses":2,"status":"full"},{"bad":1}],"max_active_links":20}
        """
        let list = try JSONDecoder().decode(GroupInviteLinkList.self, from: Data(listJSON.utf8))
        XCTAssertEqual(list.links.count, 2)
        XCTAssertEqual(list.links[0].usedCount, 23)
        XCTAssertTrue(list.links[0].requireReview)
        XCTAssertNotNil(list.links[0].expiresAt)
        XCTAssertEqual(list.links[1].status, .full)
        XCTAssertEqual(list.links[1].usedCount, 2)
        XCTAssertEqual(list.maxActiveLinks, 20)

        let revoked = try JSONDecoder().decode(GroupInviteLinkPreview.self, from: Data("""
        {"code":"\(Self.code)","status":"revoked","require_review":false,"room":null,"is_member":false,"is_banned":false,"pending_review":false}
        """.utf8))
        XCTAssertNil(revoked.room)
        XCTAssertEqual(V4InviteJoinState.from(preview: revoked), .revoked)
        let active = try JSONDecoder().decode(GroupInviteLinkPreview.self, from: Data("""
        {"code":"\(Self.code)","status":"active","require_review":true,"room":{"id":"r","name":"Ofertas","avatar_url":"","member_count":12},"pending_review":true}
        """.utf8))
        XCTAssertEqual(active.room?.memberCount, 12)
        XCTAssertNil(active.room?.avatarURL)
        XCTAssertEqual(V4InviteJoinState.from(preview: active), .pendingReview)

        let join = try JSONDecoder().decode(GroupInviteLinkJoinResult.self, from: Data(#"{"result":"pending_review","room_id":"r","join_request":{"id":"j","room_id":"r","applicant_id":"me","status":0}}"#.utf8))
        XCTAssertEqual(join.result, .pendingReview)
        XCTAssertEqual(join.joinRequest?.id, "j")
    }

    // MARK: 控制器

    func testLinksControllerLoadsAndPicksCurrent() async {
        let api = InviteLinkStub(list: .success(GroupInviteLinkList(links: [
            link(id: "new", expiresIn: 3600), link(id: "old", revoked: true), link(id: "full", maxUses: 1, used: 1),
        ])))
        let controller = V4InviteLinksController(roomID: "room-1", api: api, now: { self.now })
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .loaded)
        XCTAssertEqual(controller.currentLink?.id, "new")
        XCTAssertEqual(controller.otherLinks.map(\.id), ["old", "full"])
        XCTAssertEqual(controller.activeCount, 1)
        XCTAssertTrue(controller.canCreateMore)
        XCTAssertEqual(controller.shareURL(for: controller.currentLink!), "https://im.example.com/g/\(Self.code)")
    }

    func testLinksControllerDegradesOnMissingEndpoint() async {
        for failure in [NetworkFailure.http(statusCode: 404, message: ""), .http(statusCode: 405, message: "")] {
            V4InviteLinkSupport.reset()
            let controller = V4InviteLinksController(roomID: "room-1", api: InviteLinkStub(list: .failure(failure)))
            await controller.load(token: "t")
            XCTAssertEqual(controller.phase, .unsupported)
            XCTAssertTrue(V4InviteLinkSupport.isMissing)
        }
        // 记住之后不再请求。
        let stub = InviteLinkStub(list: .success(GroupInviteLinkList(links: [])))
        let again = V4InviteLinksController(roomID: "room-1", api: stub)
        await again.load(token: "t")
        XCTAssertEqual(again.phase, .unsupported)
        let calls = await stub.calls
        XCTAssertTrue(calls.isEmpty)
    }

    func testLinksControllerKeepsSupportOnBusinessNotFound() async {
        let controller = V4InviteLinksController(roomID: "room-1", api: InviteLinkStub(list: .failure(NetworkFailure.http(statusCode: 404, message: "群不存在", serverCode: 40401))))
        await controller.load(token: "t")
        if case .failed = controller.phase {} else { XCTFail("带业务码的 404 不是旧服务端") }
        XCTAssertFalse(V4InviteLinkSupport.isMissing)
    }

    func testLinksControllerCreateResetDelete() async {
        RedCodeL10n.override = .english
        let api = InviteLinkStub(list: .success(GroupInviteLinkList(links: [link(id: "a", expiresIn: 3600)])))
        let controller = V4InviteLinksController(roomID: "room-1", api: api, now: { self.now })
        await controller.load(token: "t")

        // 不合法的设置不发请求。
        let rejected = await controller.create(draft: V4InviteLinkDraft(expiresInSeconds: 10), token: "t")
        XCTAssertFalse(rejected)
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("v4_groups_link_error_expiry"))
        var calls = await api.calls
        XCTAssertFalse(calls.contains { $0.hasPrefix("create") })

        let created = await controller.create(draft: V4InviteLinkDraft(expiresInSeconds: 86_400, maxUses: 5, requireReview: true), token: "t")
        XCTAssertTrue(created)
        XCTAssertEqual(controller.links.first?.id, "created")
        calls = await api.calls
        XCTAssertTrue(calls.contains("create:86400:5:true"))

        await controller.reset(controller.links[0], token: "t")
        XCTAssertEqual(controller.links.first?.id, "reset-new")
        XCTAssertEqual(controller.links.first { $0.id == "created" }?.revokedAt != nil, true)
        XCTAssertEqual(controller.currentLink?.id, "reset-new")

        await controller.delete(controller.links[0], token: "t")
        XCTAssertFalse(controller.links.contains { $0.id == "reset-new" })
        XCTAssertEqual(controller.toast, RedCodeL10n.string("v4_groups_link_deleted"))

        await api.setCreateFailure(NetworkFailure.http(statusCode: 422, message: "每个群最多保留 20 个有效邀请链接", serverCode: 50001))
        _ = await controller.create(draft: V4InviteLinkDraft(), token: "t")
        XCTAssertEqual(controller.errorMessage, RedCodeL10n.string("v4_groups_link_error_max"))
    }

    func testJoinControllerFlows() async {
        // 直接加入。
        var api = InviteLinkStub(preview: .success(preview()))
        var controller = V4GroupJoinByLinkController(api: api, extras: nil, code: "https://x.mx/g/\(Self.code)")
        XCTAssertEqual(controller.code, Self.code)
        await controller.load(token: "t")
        XCTAssertEqual(controller.state, .canJoin)
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .member)
        XCTAssertEqual(controller.joinedRoomID, "room-1")

        // 需审核 → 提交后待审核。
        api = InviteLinkStub(preview: .success(preview(review: true)), join: .success(GroupInviteLinkJoinResult(result: .pendingReview, roomID: "room-1")))
        controller = V4GroupJoinByLinkController(api: api, extras: nil, code: Self.code)
        await controller.load(token: "t")
        XCTAssertEqual(controller.state, .needsReview)
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .pendingReview)
        XCTAssertNil(controller.joinedRoomID)

        // 加入时满员（41002）→ 状态变为满员；网络错误 → 状态不变，给提示。
        api = InviteLinkStub(preview: .success(preview()), join: .failure(NetworkFailure.http(statusCode: 410, message: "邀请链接已达到人数上限", serverCode: 41002)))
        controller = V4GroupJoinByLinkController(api: api, extras: nil, code: Self.code)
        await controller.load(token: "t")
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .full)
        api = InviteLinkStub(preview: .success(preview()), join: .failure(NetworkFailure(kind: .offline, message: "")))
        controller = V4GroupJoinByLinkController(api: api, extras: nil, code: Self.code)
        await controller.load(token: "t")
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .canJoin)
        XCTAssertNotNil(controller.notice)

        // 已在群内（40903）也直接进入群聊。
        api = InviteLinkStub(preview: .success(preview()), join: .failure(NetworkFailure.http(statusCode: 409, message: "", serverCode: 40903)))
        controller = V4GroupJoinByLinkController(api: api, extras: nil, code: Self.code)
        await controller.load(token: "t")
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .member)
        XCTAssertEqual(controller.joinedRoomID, "room-1")
    }

    func testJoinControllerApprovedRequestUsesRoomJoin() async {
        var behavior = GroupExtrasBehavior()
        behavior.joinStatus = GroupJoinStatus(
            room: GroupJoinRoom(id: "room-1", name: "Ofertas"), isMember: false, joinApprovalRequired: true,
            request: GroupJoinRequest(id: "j", roomID: "room-1", applicantID: "me", status: .approved)
        )
        let extras = GroupExtrasStub(behavior)
        let api = InviteLinkStub(preview: .success(preview(review: true)))
        let controller = V4GroupJoinByLinkController(api: api, extras: extras, code: Self.code)
        await controller.load(token: "t")
        XCTAssertEqual(controller.state, .approved)
        await controller.performPrimary(token: "t")
        XCTAssertEqual(controller.state, .member)
        let extrasCalls = await extras.calls
        XCTAssertTrue(extrasCalls.contains("joinGroup:room-1"))
        let linkCalls = await api.calls
        XCTAssertFalse(linkCalls.contains { $0.hasPrefix("join:") }, "审核通过后不再走链接加入")
    }

    func testJoinControllerLoadFailuresAndInput() async {
        var controller = V4GroupJoinByLinkController(api: InviteLinkStub(preview: .failure(NetworkFailure.http(statusCode: 404, message: "", serverCode: 40401))), extras: nil, code: Self.code)
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .failed(.notFound))
        controller = V4GroupJoinByLinkController(api: InviteLinkStub(preview: .failure(NetworkFailure.http(statusCode: 404, message: ""))), extras: nil, code: Self.code)
        await controller.load(token: "t")
        XCTAssertEqual(controller.phase, .failed(.unsupported))

        controller = V4GroupJoinByLinkController(api: InviteLinkStub(preview: .success(preview())), extras: nil, code: nil)
        XCTAssertEqual(controller.phase, .idle)
        XCTAssertFalse(controller.submitInput("hola"))
        XCTAssertTrue(controller.inputInvalid)
        XCTAssertFalse(controller.submitInput("  "))
        XCTAssertFalse(controller.inputInvalid)
        XCTAssertTrue(controller.submitInput("chatly.mx/g/\(Self.code)"))
        await controller.load(token: "t")
        XCTAssertEqual(controller.state, .canJoin)
    }
}

/// 邀请链接接口桩（记录调用，按配置成功或失败）。
actor InviteLinkStub: GroupInviteLinkAPIService {
    private(set) var calls: [String] = []
    private var list: Result<GroupInviteLinkList, Error>
    private var preview: Result<GroupInviteLinkPreview, Error>
    private var join: Result<GroupInviteLinkJoinResult, Error>
    private var createFailure: Error?

    init(
        list: Result<GroupInviteLinkList, Error> = .success(GroupInviteLinkList(links: [])),
        preview: Result<GroupInviteLinkPreview, Error> = .failure(NetworkFailure(kind: .notFound, message: "")),
        join: Result<GroupInviteLinkJoinResult, Error> = .success(GroupInviteLinkJoinResult(result: .joined, roomID: "room-1"))
    ) {
        self.list = list
        self.preview = preview
        self.join = join
    }

    func setCreateFailure(_ error: Error) { createFailure = error }

    nonisolated var inviteLinkSiteURL: URL? { URL(string: "https://im.example.com") }

    func listInviteLinks(roomID: String, token: String) async throws -> GroupInviteLinkList {
        calls.append("list:\(roomID)")
        return try list.get()
    }

    func createInviteLink(roomID: String, request: CreateGroupInviteLinkRequest, token: String) async throws -> GroupInviteLink {
        calls.append("create:\(request.expiresInSeconds.map(String.init) ?? "nil"):\(request.maxUses.map(String.init) ?? "nil"):\(request.requireReview)")
        if let createFailure { throw createFailure }
        return GroupInviteLink(id: "created", roomID: roomID, code: V4GroupsModelTests.code, maxUses: request.maxUses, requireReview: request.requireReview)
    }

    func resetInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLinkResetResult {
        calls.append("reset:\(linkID)")
        return GroupInviteLinkResetResult(
            revoked: GroupInviteLink(id: linkID, roomID: roomID, code: V4GroupsModelTests.code, revokedAt: Date(), status: .revoked),
            link: GroupInviteLink(id: "reset-new", roomID: roomID, code: V4GroupsModelTests.code)
        )
    }

    func deleteInviteLink(roomID: String, linkID: String, token: String) async throws -> GroupInviteLink {
        calls.append("delete:\(linkID)")
        return GroupInviteLink(id: linkID, roomID: roomID, code: V4GroupsModelTests.code)
    }

    func fetchInviteLinkPreview(code: String, token: String) async throws -> GroupInviteLinkPreview {
        calls.append("preview:\(code)")
        return try preview.get()
    }

    func joinViaInviteLink(code: String, token: String) async throws -> GroupInviteLinkJoinResult {
        calls.append("join:\(code)")
        return try join.get()
    }
}
