import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// v4 聊天页（011 T027）：气泡类型选择、连续消息合并、未读分隔线、发送者名与转发来源规则、顶栏副标题、
/// 相册与气泡尺寸。
@MainActor
final class V4ChatTimelineTests: XCTestCase {
    private var calendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "America/Mexico_City")!
        return calendar
    }

    private func at(_ day: Int, _ hour: Int, _ minute: Int = 0) -> Date {
        calendar.date(from: DateComponents(year: 2026, month: 11, day: day, hour: hour, minute: minute))!
    }

    private func attachment(_ key: String, mime: String = "image/jpeg") -> ChatMessageAttachment {
        ChatMessageAttachment(
            key: key, name: nil, mimeType: mime, size: 1_024, width: 1_200, height: 800,
            durationMilliseconds: nil, thumbnailKey: nil
        )
    }

    private func part(_ position: Int, _ type: ChatMessageType, key: String? = nil, text: String? = nil) -> ChatMessagePart {
        ChatMessagePart(position: position, partType: type, text: text, attachment: key.map { attachment($0) })
    }

    private func message(
        _ id: String,
        from sender: String = "u2",
        _ content: String = "hola",
        type: ChatMessageType = .text,
        at date: Date? = nil,
        parts: [ChatMessagePart] = [],
        deleted: Bool = false,
        byAdmin: Bool = false
    ) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: "r1",
            senderID: sender,
            senderName: sender,
            content: content,
            messageType: type,
            timestamp: date ?? at(20, 10),
            isDeleted: deleted,
            recalledByAdmin: byAdmin,
            parts: parts
        )
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: 气泡类型

    func testBubbleKindForTextSystemAndRecalled() {
        XCTAssertEqual(V4BubbleKind.resolve(message("m1")), .text)
        XCTAssertEqual(V4BubbleKind.resolve(message("m1", "Ana se unió al grupo", type: .system)), .system)
        XCTAssertEqual(V4BubbleKind.resolve(message("m1", deleted: true)), .recalled(byAdmin: false))
        XCTAssertEqual(V4BubbleKind.resolve(message("m1", deleted: true, byAdmin: true)), .recalled(byAdmin: true))
        // 撤回优先于其它判断（撤回的图片消息也只显示提示）。
        XCTAssertEqual(
            V4BubbleKind.resolve(message("m1", "", type: .image, parts: [part(0, .image, key: "a.jpg")], deleted: true)),
            .recalled(byAdmin: false)
        )
        XCTAssertTrue(V4BubbleKind.system.isNotice)
        XCTAssertTrue(V4BubbleKind.recalled(byAdmin: false).isNotice)
        XCTAssertFalse(V4BubbleKind.text.isNotice)
    }

    func testBubbleKindForAttachments() {
        let image = message("m1", "[图片]", type: .image, parts: [part(0, .image, key: "a.jpg")])
        XCTAssertEqual(V4BubbleKind.resolve(image), .media(count: 1), "服务端占位摘要不算说明文字")
        XCTAssertTrue(V4BubbleKind.resolve(image).isMedia)

        let captioned = message("m1", "Factura de noviembre", type: .image, parts: [part(0, .image, key: "a.jpg")])
        XCTAssertEqual(V4BubbleKind.resolve(captioned), .media(count: 1), "带说明的图片仍是图片气泡，说明在图片下方")

        let album = message("m1", "", type: .mixed, parts: [
            part(0, .image, key: "a.jpg"), part(1, .image, key: "b.jpg"), part(2, .video, key: "c.mp4"),
        ])
        XCTAssertEqual(V4BubbleKind.resolve(album), .media(count: 3), "多张图片 / 视频为相册")

        let voice = message("m1", "[语音]", type: .audio, parts: [part(0, .audio, key: "v.m4a")])
        XCTAssertEqual(V4BubbleKind.resolve(voice), .voice)
        let file = message("m1", "[文件]", type: .file, parts: [part(0, .file, key: "guia.pdf")])
        XCTAssertEqual(V4BubbleKind.resolve(file), .file)
        let files = message("m1", "", type: .mixed, parts: [part(0, .file, key: "a.pdf"), part(1, .file, key: "b.pdf")])
        XCTAssertEqual(V4BubbleKind.resolve(files), .file)

        let fileWithText = message("m1", "Te mando la guía", type: .mixed, parts: [part(0, .file, key: "guia.pdf")])
        XCTAssertEqual(V4BubbleKind.resolve(fileWithText), .mixed)
        let imageAndFile = message("m1", "", type: .mixed, parts: [part(0, .image, key: "a.jpg"), part(1, .file, key: "b.pdf")])
        XCTAssertEqual(V4BubbleKind.resolve(imageAndFile), .mixed)
        let twoVoices = message("m1", "", type: .mixed, parts: [part(0, .audio, key: "a.m4a"), part(1, .audio, key: "b.m4a")])
        XCTAssertEqual(V4BubbleKind.resolve(twoVoices), .mixed)
    }

    func testBubbleKindForPollDependsOnPollSupport() {
        let poll = message("m1", "¿Qué día?", parts: [
            ChatMessagePart(position: 0, partType: .text, text: "¿Qué día?", extra: ChatMessagePart.Extra(pollID: "p1")),
        ])
        XCTAssertEqual(V4BubbleKind.resolve(poll, pollsAvailable: true), .poll(id: "p1"))
        XCTAssertEqual(V4BubbleKind.resolve(poll, pollsAvailable: false), .text, "没有投票能力时按普通文字显示问题")
    }

    func testBubbleKindForUnknownContentFollowsPlaceholderRule() {
        // 类型未知、没有文字：占位气泡。
        let unknown = message("m1", "", type: .unknown("hologram"))
        XCTAssertEqual(V4BubbleKind.resolve(unknown), .unsupported)
        XCTAssertEqual(V4MessageText.displayText(unknown), UnsupportedMessageText.placeholder)
        XCTAssertFalse(RedCodeUserText.containsCJK(V4MessageText.displayText(unknown)))

        // 类型未知但有文字：显示文字。
        let unknownWithText = message("m1", "Mensaje nuevo", type: .unknown("hologram"))
        XCTAssertEqual(V4BubbleKind.resolve(unknownWithText), .text)
        XCTAssertEqual(V4MessageText.displayText(unknownWithText), "Mensaje nuevo")

        // 只有不认识的分片：占位，不出现空白气泡。
        let unknownPart = message("m1", "", type: .mixed, parts: [part(0, .unknown("hologram"))])
        XCTAssertEqual(V4BubbleKind.resolve(unknownPart), .unsupported)

        // 类型未知但带认识的附件：附件照常显示并补占位文字。
        let unknownWithImage = message("m1", "", type: .unknown("hologram"), parts: [part(0, .image, key: "a.jpg")])
        XCTAssertEqual(V4BubbleKind.resolve(unknownWithImage), .mixed)
        XCTAssertEqual(V4MessageText.displayText(unknownWithImage), UnsupportedMessageText.placeholder)
    }

    func testVisibleTextDropsServerPlaceholderOnlyWhenAttachmentsExist() {
        let image = message("m1", " [图片] ", type: .image, parts: [part(0, .image, key: "a.jpg")])
        XCTAssertEqual(V4MessageText.visibleText(image), "")
        XCTAssertEqual(V4MessageText.displayText(image), "", "图片由附件区显示，不再重复占位文字")
        let typed = message("m1", "[图片]")
        XCTAssertEqual(V4MessageText.visibleText(typed), "[图片]", "没有附件时是用户自己输入的文字")
        let imageWithoutAttachment = message("m1", "", type: .image)
        XCTAssertEqual(V4MessageText.displayText(imageWithoutAttachment), "[\(RedCodeL10n.string("chat_type_image"))]")
        XCTAssertTrue(V4MessageText.isPlaceholderSummary("[图片] [文件]"))
        XCTAssertFalse(V4MessageText.isPlaceholderSummary("[图片] hola"))
        XCTAssertEqual(MessageBubble.isPlaceholderSummary("[语音]"), V4MessageText.isPlaceholderSummary("[语音]"))
    }

    /// 群里反馈：图片 + 文字同发，气泡出现“你好 [图片]”。服务端摘要 = 文字 + 占位 token。
    func testVisibleTextDropsPlaceholderTokenFromMixedSummary() {
        let withParts = message("m1", "你好 [图片]", type: .mixed, parts: [part(0, .text, text: "你好"), part(1, .image, key: "a.jpg")])
        XCTAssertEqual(V4MessageText.visibleText(withParts), "你好")
        XCTAssertEqual(V4MessageText.displayText(withParts), "你好")
        // 用户文字里自己写的方括号保留（以文字部件为准）。
        let typed = message("m1", "[图片] 好 [图片]", type: .mixed, parts: [part(0, .image, key: "a.jpg"), part(1, .text, text: "好"), part(2, .image, key: "b.jpg")])
        XCTAssertEqual(V4MessageText.visibleText(typed), "好")
        // 无部件信息（缓存/回填）：只去首尾 token。
        let noParts = message("m1", "[图片] mira [图片] esto [语音]", type: .mixed, parts: [part(0, .image, key: "a.jpg")])
        XCTAssertEqual(V4MessageText.visibleText(noParts), "mira [图片] esto")
        // 没有附件：原样。
        XCTAssertEqual(V4MessageText.visibleText(message("m1", "你好 [图片]")), "你好 [图片]")
        // 置顶摘要不再重复占位。
        XCTAssertFalse(ChatPinnedPresentation.fullText(withParts).contains("[图片]"))
    }

    // MARK: 时间线

    private func build(
        _ messages: [ChatMessage],
        isGroup: Bool,
        unreadAnchorID: String? = nil
    ) -> [V4TimelineItem] {
        V4ChatTimeline.build(
            messages: messages,
            currentUserID: "me",
            isGroup: isGroup,
            unreadAnchorID: unreadAnchorID,
            calendar: calendar
        ) { date in "día \(self.calendar.component(.day, from: date))" }
    }

    private func layouts(_ items: [V4TimelineItem]) -> [String: V4MessageLayout] {
        var result: [String: V4MessageLayout] = [:]
        for case .message(let message, let layout) in items { result[message.id] = layout }
        return result
    }

    func testGroupTimelineMergesConsecutiveMessagesFromSameSender() {
        let items = build([
            message("a1", from: "ana", at: at(20, 10, 0)),
            message("a2", from: "ana", at: at(20, 10, 1)),
            message("a3", from: "ana", at: at(20, 10, 2)),
            message("b1", from: "beto", at: at(20, 10, 3)),
            message("me1", from: "me", at: at(20, 10, 4)),
            message("me2", from: "me", at: at(20, 10, 5)),
        ], isGroup: true)
        XCTAssertEqual(items.map(\.id), ["day-2026-11-20", "a1", "a2", "a3", "b1", "me1", "me2"])
        let layout = layouts(items)

        // 一组里：第一条显示名字，最后一条显示头像与尾巴，中间的两者都不显示但留出头像位。
        XCTAssertEqual(layout["a1"], V4MessageLayout(
            kind: .text, isOutgoing: false, isContinuation: false,
            showsSenderName: true, showsAvatar: false, reservesAvatarSpace: true, hasTail: false
        ))
        XCTAssertEqual(layout["a2"], V4MessageLayout(
            kind: .text, isOutgoing: false, isContinuation: true,
            showsSenderName: false, showsAvatar: false, reservesAvatarSpace: true, hasTail: false
        ))
        XCTAssertEqual(layout["a3"], V4MessageLayout(
            kind: .text, isOutgoing: false, isContinuation: true,
            showsSenderName: false, showsAvatar: true, reservesAvatarSpace: true, hasTail: true
        ))
        XCTAssertEqual(layout["b1"], V4MessageLayout(
            kind: .text, isOutgoing: false, isContinuation: false,
            showsSenderName: true, showsAvatar: true, reservesAvatarSpace: true, hasTail: true
        ))
        // 自己的消息：不显示名字与头像，也不留头像位。
        XCTAssertEqual(layout["me1"], V4MessageLayout(kind: .text, isOutgoing: true, isContinuation: false, hasTail: false))
        XCTAssertEqual(layout["me2"], V4MessageLayout(kind: .text, isOutgoing: true, isContinuation: true, hasTail: true))
    }

    func testPrivateTimelineNeverShowsSenderNameOrAvatar() {
        let items = build([
            message("a1", from: "ana", at: at(20, 10, 0)),
            message("a2", from: "ana", at: at(20, 10, 1)),
            message("me1", from: "me", at: at(20, 10, 2)),
        ], isGroup: false)
        for layout in layouts(items).values {
            XCTAssertFalse(layout.showsSenderName)
            XCTAssertFalse(layout.showsAvatar)
            XCTAssertFalse(layout.reservesAvatarSpace)
        }
        XCTAssertEqual(layouts(items)["a1"]?.hasTail, false)
        XCTAssertEqual(layouts(items)["a2"]?.hasTail, true)
        XCTAssertEqual(layouts(items)["a2"]?.isContinuation, true)
    }

    func testDaySeparatorsAndNoticesBreakGroups() {
        let items = build([
            message("a1", from: "ana", at: at(19, 23, 58)),
            message("a2", from: "ana", at: at(20, 0, 1)),
            message("sys", from: "ana", "Ana fijó un mensaje", type: .system, at: at(20, 0, 2)),
            message("a3", from: "ana", at: at(20, 0, 3)),
            message("gone", from: "ana", at: at(20, 0, 4), deleted: true),
            message("a4", from: "ana", at: at(20, 0, 5)),
        ], isGroup: true)
        XCTAssertEqual(items.map(\.id), ["day-2026-11-19", "a1", "day-2026-11-20", "a2", "sys", "a3", "gone", "a4"])
        guard case .day(_, let label) = items[2] else { return XCTFail("应为日期分隔") }
        XCTAssertEqual(label, "día 20")
        let layout = layouts(items)
        // 跨天不合并。
        XCTAssertEqual(layout["a1"]?.hasTail, true)
        XCTAssertEqual(layout["a2"]?.isContinuation, false)
        XCTAssertEqual(layout["a2"]?.showsSenderName, true)
        // 系统消息与撤回提示夹在中间：前后各自成组。
        XCTAssertEqual(layout["a2"]?.hasTail, true)
        XCTAssertEqual(layout["a3"]?.isContinuation, false)
        XCTAssertEqual(layout["a3"]?.showsAvatar, true)
        XCTAssertEqual(layout["a4"]?.showsSenderName, true)
        // 提示类没有头像、名字与尾巴。
        XCTAssertEqual(layout["sys"], V4MessageLayout(kind: .system, isOutgoing: false, hasTail: false))
        XCTAssertEqual(layout["gone"]?.kind, .recalled(byAdmin: false))
        XCTAssertEqual(layout["gone"]?.reservesAvatarSpace, false)
    }

    func testUnreadSeparatorIsInsertedBeforeAnchorAndBreaksGroup() {
        let items = build([
            message("a1", from: "ana", at: at(20, 10, 0)),
            message("a2", from: "ana", at: at(20, 10, 1)),
            message("a3", from: "ana", at: at(20, 10, 2)),
        ], isGroup: true, unreadAnchorID: "a2")
        XCTAssertEqual(items.map(\.id), ["day-2026-11-20", "a1", V4TimelineItem.unreadSeparatorID, "a2", "a3"])
        let layout = layouts(items)
        XCTAssertEqual(layout["a1"]?.hasTail, true, "分隔线前的一条收尾")
        XCTAssertEqual(layout["a1"]?.showsAvatar, true)
        XCTAssertEqual(layout["a2"]?.isContinuation, false, "分隔线后的第一条重新起组")
        XCTAssertEqual(layout["a2"]?.showsSenderName, true)
        XCTAssertEqual(layout["a3"]?.isContinuation, true)

        // 新的一天正好从未读处开始：先日期，再未读线。
        let nextDay = build([
            message("a1", from: "ana", at: at(19, 22)),
            message("a2", from: "ana", at: at(20, 9)),
        ], isGroup: false, unreadAnchorID: "a2")
        XCTAssertEqual(nextDay.map(\.id), ["day-2026-11-19", "a1", "day-2026-11-20", V4TimelineItem.unreadSeparatorID, "a2"])

        // 找不到锚点（消息已不在列表里）就不画。
        XCTAssertFalse(build([message("a1")], isGroup: false, unreadAnchorID: "nope").contains(.unreadSeparator))
        XCTAssertTrue(build([], isGroup: true).isEmpty)
    }

    func testUnreadAnchorUsesLastReadPositionWhenLoaded() {
        let messages = [
            message("m1", from: "ana"), message("m2", from: "me"), message("m3", from: "ana"),
            message("m4", from: "me"), message("m5", from: "ana"), message("m6", from: "ana"),
        ]
        func anchor(_ lastRead: String?, _ unread: Int) -> String? {
            V4ChatTimeline.unreadAnchorID(messages: messages, lastReadMessageID: lastRead, unreadCount: unread, currentUserID: "me")
        }
        XCTAssertEqual(anchor("m3", 2), "m5", "已读位置之后第一条他人消息（跳过自己发的）")
        XCTAssertEqual(anchor("m1", 3), "m3")
        XCTAssertNil(anchor("m6", 1), "已读位置之后没有他人消息")
        XCTAssertNil(anchor("m3", 0), "没有未读不画")
        // 已读位置不在已加载范围：按未读数从末尾往前数他人消息。
        XCTAssertEqual(anchor("older", 2), "m5")
        XCTAssertEqual(anchor(nil, 1), "m6")
        XCTAssertEqual(anchor(nil, 3), "m3")
        XCTAssertEqual(anchor(nil, 50), "m1", "已加载的他人消息不足未读数时取最早的一条")
    }

    func testUnreadAnchorIgnoresSystemAndRecalledMessages() {
        let messages = [
            message("m1", from: "ana"),
            message("sys", from: "ana", type: .system),
            message("gone", from: "ana", deleted: true),
            message("m2", from: "ana"),
        ]
        XCTAssertEqual(
            V4ChatTimeline.unreadAnchorID(messages: messages, lastReadMessageID: "m1", unreadCount: 1, currentUserID: "me"),
            "m2"
        )
        XCTAssertNil(V4ChatTimeline.unreadAnchorID(messages: [], lastReadMessageID: nil, unreadCount: 3, currentUserID: "me"))
        XCTAssertNil(
            V4ChatTimeline.unreadAnchorID(messages: [message("m1", from: "me")], lastReadMessageID: nil, unreadCount: 3, currentUserID: "me"),
            "只有自己的消息时不画"
        )
    }

    // MARK: 发送者名与转发来源

    func testGroupSenderNameRulesStillFollowRemarkAndPrivacySwitch() {
        // 气泡顶部的发送者名沿用现有规则（`GroupPolicy.senderDisplayName`）：备注 > 昵称 > 账号；
        // 开关开启时普通成员之间昵称为空不回落账号。
        let members = [
            RoomMember(userID: "owner", username: "5215500000001", nickname: "Dueña", role: "owner"),
            RoomMember(userID: "ana", username: "5215500000002", nickname: "Ana", role: "member"),
            RoomMember(userID: "sinapodo", username: "5215500000003", nickname: nil, role: "member"),
        ]
        let policy = GroupPolicy(currentUserID: "me", ownerID: "owner", memberRole: "member")
        func name(_ senderID: String, raw: String, adminOnly: Bool, remarks: [String: String] = [:], friends: Set<String> = []) -> String {
            GroupPolicy.senderDisplayName(
                policy: policy, senderID: senderID, rawName: raw, currentUserID: "me", members: members,
                profileAdminOnly: adminOnly, friendIDs: friends, remarks: remarks
            )
        }
        XCTAssertEqual(name("ana", raw: "Ana", adminOnly: false), "Ana")
        XCTAssertEqual(name("ana", raw: "Ana", adminOnly: true, remarks: ["ana": "Clienta Ana"], friends: ["ana"]), "Clienta Ana")
        XCTAssertEqual(name("sinapodo", raw: "5215500000003", adminOnly: false), "5215500000003")
        let restricted = name("sinapodo", raw: "5215500000003", adminOnly: true)
        XCTAssertNotEqual(restricted, "5215500000003", "昵称为空时不回落账号")
        XCTAssertFalse(restricted.contains("5215500000003"))
    }

    func testForwardLabelPrefersRemarkThenNicknameAndRespectsPrivacySwitch() {
        let withNickname = ChatMessageForwardSource(messageID: "m0", senderID: "u3", senderNickname: "Carlos", senderUsername: "5215500000009")
        XCTAssertEqual(V4ForwardLabel.name(for: withNickname, remarks: [:], profileAdminOnly: false), "Carlos")
        XCTAssertEqual(V4ForwardLabel.name(for: withNickname, remarks: ["u3": "Proveedor"], profileAdminOnly: true), "Proveedor")
        XCTAssertEqual(V4ForwardLabel.text(for: withNickname, remarks: [:], profileAdminOnly: false), "Reenviado de Carlos")

        let onlyUsername = ChatMessageForwardSource(messageID: "m0", senderID: "u3", senderUsername: "5215500000009")
        XCTAssertEqual(V4ForwardLabel.name(for: onlyUsername, remarks: [:], profileAdminOnly: false), "5215500000009")
        XCTAssertNil(V4ForwardLabel.name(for: onlyUsername, remarks: [:], profileAdminOnly: true), "开关开启时不回落账号")
        XCTAssertEqual(V4ForwardLabel.text(for: onlyUsername, remarks: [:], profileAdminOnly: true), "Mensaje reenviado")

        let anonymous = ChatMessageForwardSource(messageID: "m0")
        XCTAssertEqual(V4ForwardLabel.text(for: anonymous, remarks: [:], profileAdminOnly: false), "Mensaje reenviado")
    }

    // MARK: 顶栏副标题

    func testGroupMemberCountOnlyForOwnerAndAdmins() {
        let owner = GroupPolicy(currentUserID: "me", ownerID: "me")
        XCTAssertEqual(V4ChatSubtitle.groupMemberCount(policy: owner, memberCount: 12), RedCodeL10n.format("group_member_count", 12))
        let admin = GroupPolicy(currentUserID: "me", ownerID: "boss", adminIDs: ["me"])
        XCTAssertNotNil(V4ChatSubtitle.groupMemberCount(policy: admin, memberCount: 12))
        let adminByRole = GroupPolicy(currentUserID: "me", ownerID: "boss", memberRole: "Admin")
        XCTAssertNotNil(V4ChatSubtitle.groupMemberCount(policy: adminByRole, memberCount: 12))

        let member = GroupPolicy(currentUserID: "me", ownerID: "boss", memberRole: "member")
        XCTAssertNil(V4ChatSubtitle.groupMemberCount(policy: member, memberCount: 12), "普通成员不显示成员数量（v3 隐私规则）")
        XCTAssertNil(V4ChatSubtitle.groupMemberCount(policy: nil, memberCount: 12), "群策略还没加载时不显示")
        XCTAssertNil(V4ChatSubtitle.groupMemberCount(policy: owner, memberCount: 0))
    }

    // MARK: 尺寸

    func testBubbleMetrics() {
        XCTAssertEqual(V4BubbleMetrics.maxWidth(contentWidth: 390), (390 - 20) * 0.78, accuracy: 0.001)
        XCTAssertEqual(V4BubbleMetrics.maxWidth(contentWidth: 1_024), 480, "宽屏上限 480")
        XCTAssertEqual(V4BubbleMetrics.mediaWidth(contentWidth: 390), (390 - 20) * 0.78, accuracy: 0.001, "窄屏图片气泡不超过气泡上限")
        XCTAssertEqual(V4BubbleMetrics.mediaWidth(contentWidth: 430), 300)

        XCTAssertEqual(V4BubbleMetrics.coverHeight(width: 300, pixelWidth: 1_200, pixelHeight: 800), 200)
        XCTAssertEqual(V4BubbleMetrics.coverHeight(width: 300, pixelWidth: nil, pixelHeight: nil), 200, "没有尺寸信息用 3:2")
        XCTAssertEqual(V4BubbleMetrics.coverHeight(width: 300, pixelWidth: 4_000, pixelHeight: 300), 120, "超宽图不低于 120")
        XCTAssertEqual(V4BubbleMetrics.coverHeight(width: 300, pixelWidth: 600, pixelHeight: 2_400), 360, "长图不高于 360")
        XCTAssertEqual(V4BubbleMetrics.coverHeight(width: 300, pixelWidth: 0, pixelHeight: 100), 200)
    }

    func testAlbumLayouts() {
        let two = V4AlbumLayout(count: 2, width: 300)
        XCTAssertEqual(two.size, CGSize(width: 300, height: 170))
        XCTAssertEqual(two.frames, [CGRect(x: 0, y: 0, width: 149, height: 170), CGRect(x: 151, y: 0, width: 149, height: 170)])

        let three = V4AlbumLayout(count: 3, width: 300)
        XCTAssertEqual(three.size.height, 220)
        XCTAssertEqual(three.frames.count, 3)
        XCTAssertEqual(three.frames[0].height, 220, "第一张占满左侧整列")
        XCTAssertEqual(three.frames[0].width, three.frames[1].width * 2, accuracy: 0.001, "2fr : 1fr")
        XCTAssertEqual(three.frames[1].maxY + V4AlbumLayout.gap, three.frames[2].minY, accuracy: 0.001)
        XCTAssertEqual(three.frames[2].maxY, 220, accuracy: 0.001)

        let four = V4AlbumLayout(count: 4, width: 300)
        XCTAssertEqual(four.size.height, 260)
        XCTAssertEqual(four.frames[3].origin, CGPoint(x: 151, y: 131))

        let seven = V4AlbumLayout(count: 7, width: 300)
        XCTAssertEqual(seven.frames.count, 7)
        XCTAssertEqual(seven.size.height, 3 * 100 + 2 * 2, "更多图片三列、每行 100")
        XCTAssertEqual(seven.frames[6].origin, CGPoint(x: 0, y: 204))
        for layout in [two, three, four, seven] {
            for frame in layout.frames {
                XCTAssertLessThanOrEqual(frame.maxX, layout.size.width + 0.001)
                XCTAssertLessThanOrEqual(frame.maxY, layout.size.height + 0.001)
            }
        }
        XCTAssertEqual(V4AlbumLayout(count: 1, width: 300).frames.count, 1)
        XCTAssertTrue(V4AlbumLayout(count: 0, width: 300).frames.isEmpty)
    }

    func testVoiceWaveformIsStablePerKeyAndWithinRange() {
        let first = V4VoiceWaveform.bars(seed: "messages/r1/voz-1.m4a")
        XCTAssertEqual(first.count, 34)
        XCTAssertEqual(first, V4VoiceWaveform.bars(seed: "messages/r1/voz-1.m4a"), "同一条语音每次画出来一样")
        XCTAssertNotEqual(first, V4VoiceWaveform.bars(seed: "messages/r1/voz-2.m4a"))
        XCTAssertTrue(first.allSatisfy { (4...22).contains($0) })
        XCTAssertEqual(V4VoiceWaveform.bars(seed: "").count, 34)
        XCTAssertEqual(V4VoiceRow.durationText(milliseconds: 7_400), "0:07")
        XCTAssertEqual(V4VoiceRow.durationText(milliseconds: 83_000), "1:23")
        XCTAssertEqual(V4VoiceRow.durationText(milliseconds: nil), "0:01")
    }

    func testDeliveryIconMapping() {
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .sending), .sending)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .read), .delivered)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: true, isDeleted: false, status: .failed), .failed)
        XCTAssertEqual(MessageDeliveryIcon.resolve(isSelf: false, isDeleted: false, status: .read), .none)
    }
}
