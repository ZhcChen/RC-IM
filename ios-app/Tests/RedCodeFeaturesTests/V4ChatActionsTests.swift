import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking

/// 011 T027 第二部分 2a（iOS）：消息菜单、已读堆叠、多选、转发选择、置顶轮换、会话内搜索、已读详情的纯逻辑。
@MainActor
final class V4ChatActionsTests: XCTestCase {
    override func setUp() async throws {
        RedCodeL10n.override = .spanish
    }

    override func tearDown() async throws {
        RedCodeL10n.override = nil
    }

    private let me = "me"
    private let base = Date(timeIntervalSince1970: 1_800_000_000)

    private func message(
        _ id: String,
        from sender: String = "me",
        content: String = "Hola",
        type: ChatMessageType = .text,
        status: ChatMessageStatus? = .sent,
        deleted: Bool = false,
        pinned: Bool = false,
        offset: TimeInterval = 0
    ) -> ChatMessage {
        ChatMessage(
            id: id, roomID: "r", senderID: sender, senderName: sender, content: content,
            messageType: type, status: status, timestamp: base.addingTimeInterval(offset),
            isDeleted: deleted, isPinned: pinned
        )
    }

    private func context(
        _ message: ChatMessage,
        room: ChatType = .group,
        all: Bool = true,
        translation: V4TranslationMenuState = .none,
        canPin: Bool = true,
        canRecallOthers: Bool = false,
        favorited: Bool = false
    ) -> V4MessageMenuContext {
        V4MessageMenuContext(
            message: message,
            currentUserID: me,
            roomType: room,
            isFavorited: favorited,
            canCopy: all,
            canForward: all,
            canFavorite: all,
            canTranslate: all,
            translationState: translation,
            canPin: canPin,
            canEdit: all && message.senderID == me,
            canRecallOthers: canRecallOthers
        )
    }

    // MARK: 菜单

    /// 与 v3 统一的顺序（README“消息菜单”）：每种组合的结果都必须是这个顺序的子序列。
    private let canonical: [V4MessageMenuItem] = [
        .retry, .reply, .copy, .forward, .favorite, .unfavorite, .translate, .hideTranslation, .showTranslation,
        .reads, .readTime, .pin, .unpin, .edit, .select, .recall, .delete,
    ]

    private func assertCanonicalOrder(_ items: [V4MessageMenuItem], file: StaticString = #filePath, line: UInt = #line) {
        let indices = items.map { canonical.firstIndex(of: $0)! }
        XCTAssertEqual(indices, indices.sorted(), "菜单顺序与 v3 不一致：\(items)", file: file, line: line)
        XCTAssertEqual(Set(items).count, items.count, file: file, line: line)
    }

    func testGroupOwnMessageHasFullOrderWithReadsAndDelete() {
        let items = V4MessageMenuBuilder.items(context(message("m1")))
        // 019 FR-005：自己的已发消息既可撤回（双方）也可删除（仅自己）。
        XCTAssertEqual(items, [.reply, .copy, .forward, .favorite, .translate, .reads, .pin, .edit, .select, .recall, .delete])
        assertCanonicalOrder(items)
    }

    func testAdminSeesRecallOnOthersMessageButNoReadsOrEdit() {
        let items = V4MessageMenuBuilder.items(context(message("m2", from: "ana"), canRecallOthers: true))
        XCTAssertEqual(items, [.reply, .copy, .forward, .favorite, .translate, .pin, .select, .recall, .delete])
        // 普通成员：没有撤回，仍可仅自己删除；关闭置顶开关：没有置顶。
        let member = V4MessageMenuBuilder.items(context(message("m2", from: "ana"), canPin: false))
        XCTAssertEqual(member, [.reply, .copy, .forward, .favorite, .translate, .select, .delete])
    }

    func testPrivateOwnMessageShowsReadTimeAndSavedShowsNeither() {
        let privateItems = V4MessageMenuBuilder.items(context(message("m3"), room: .privateChat))
        XCTAssertTrue(privateItems.contains(.readTime))
        XCTAssertFalse(privateItems.contains(.reads))
        let saved = V4MessageMenuBuilder.items(context(message("m3"), room: .favorite))
        XCTAssertFalse(saved.contains(.readTime))
        XCTAssertFalse(saved.contains(.reads))
        // 别人发的私聊消息：没有已读时间。
        XCTAssertFalse(V4MessageMenuBuilder.items(context(message("m4", from: "ana"), room: .privateChat)).contains(.readTime))
    }

    func testFailedLocalMessageRetriesFirstAndCanOnlyBeDiscarded() {
        let failed = message("local-1", status: .failed)
        let items = V4MessageMenuBuilder.items(context(failed, all: false))
        XCTAssertEqual(items, [.retry, .reply, .select, .delete])
        assertCanonicalOrder(items)
        // 发送中：没有已读、置顶、删除。
        let sending = V4MessageMenuBuilder.items(context(message("local-2", status: .sending), all: false))
        XCTAssertEqual(sending, [.reply, .select])
    }

    func testUnknownTypeHasNoCopyEditOrTranslateEvenIfFlagsAllow() {
        let unknown = message("m5", content: "texto", type: .unknown("hologram"))
        let items = V4MessageMenuBuilder.items(context(unknown))
        XCTAssertFalse(items.contains(.copy))
        XCTAssertFalse(items.contains(.edit))
        XCTAssertFalse(items.contains(.translate))
        XCTAssertTrue(items.contains(.reply))
        XCTAssertTrue(items.contains(.forward))
    }

    func testToggleLabelsFollowState() {
        let shown = V4MessageMenuBuilder.items(context(message("m6", from: "ana"), translation: .shown, favorited: true))
        XCTAssertTrue(shown.contains(.hideTranslation))
        XCTAssertTrue(shown.contains(.unfavorite))
        XCTAssertFalse(shown.contains(.favorite))
        let hidden = V4MessageMenuBuilder.items(context(message("m6", from: "ana"), translation: .hidden))
        XCTAssertTrue(hidden.contains(.showTranslation))
        let pinned = V4MessageMenuBuilder.items(context(message("m7", pinned: true)))
        XCTAssertTrue(pinned.contains(.unpin))
        XCTAssertFalse(pinned.contains(.pin))
        assertCanonicalOrder(shown)
        assertCanonicalOrder(pinned)
    }

    func testTranslationMenuStateResolution() {
        XCTAssertEqual(V4TranslationMenuState.resolve(nil), .none)
        let loading = MessageTranslation(original: "a", source: .es, target: .en, phase: .loading)
        XCTAssertEqual(V4TranslationMenuState.resolve(loading), .none)
        var done = MessageTranslation(original: "a", source: .es, target: .en, phase: .success, text: "b")
        XCTAssertEqual(V4TranslationMenuState.resolve(done), .shown)
        done.collapsed = true
        XCTAssertEqual(V4TranslationMenuState.resolve(done), .hidden)
    }

    func testMenuItemsAreLocalizedInAllLanguages() {
        for language in AppLanguage.allCases {
            RedCodeL10n.override = language
            for item in V4MessageMenuItem.allCases {
                let title = RedCodeL10n.string(item.titleKey)
                XCTAssertNotEqual(title, item.titleKey, "\(language) 缺少 \(item.titleKey)")
            }
        }
    }

    // MARK: 已读堆叠

    private func reader(_ id: String, at minute: Double?) -> MessageReadInfo {
        MessageReadInfo(userID: id, username: id, nickname: id.uppercased(), readAt: minute.map { base.addingTimeInterval($0 * 60) })
    }

    func testReadStackForZeroOneFiveAndMoreReaders() {
        let none = V4ReadStackModel(readers: [])
        XCTAssertTrue(none.avatars.isEmpty)
        XCTAssertEqual(none.label, "Nadie lo ha leído aún")

        let one = V4ReadStackModel(readers: [reader("a", at: 1)])
        XCTAssertEqual(one.avatars.map(\.userID), ["a"])
        XCTAssertEqual(one.label, "Leído por 1")

        let five = V4ReadStackModel(readers: (1...5).map { reader("u\($0)", at: Double($0)) })
        XCTAssertEqual(five.avatars.count, 5)
        XCTAssertEqual(five.label, "Leído por 5")

        let seven = V4ReadStackModel(readers: (1...7).map { reader("u\($0)", at: Double($0)) })
        XCTAssertEqual(seven.avatars.count, V4ReadStackModel.maxAvatars)
        XCTAssertEqual(seven.total, 7)
        XCTAssertEqual(seven.label, "Leído por 7")
        // 最近读的在前。
        XCTAssertEqual(seven.avatars.map(\.userID), ["u7", "u6", "u5", "u4", "u3"])
        // 服务端总数大于返回的名单时以总数为准。
        XCTAssertEqual(V4ReadStackModel(readers: [reader("a", at: 1)], total: 236).label, "Leído por 236")
    }

    // MARK: 多选

    func testSelectionToggleSkipsSystemAndDeletedAndPrunes() {
        var selection = V4MessageSelection()
        selection.toggle(message("a"))
        selection.toggle(message("sys", type: .system))
        selection.toggle(message("gone", deleted: true))
        XCTAssertEqual(selection.count, 1)
        selection.toggle(message("b", from: "ana"))
        XCTAssertEqual(selection.ids, ["a", "b"])
        selection.toggle(message("a"))
        XCTAssertEqual(selection.ids, ["b"])
        selection.toggle(message("a"))
        selection.prune(keeping: [message("a"), message("b", from: "ana", deleted: true)])
        XCTAssertEqual(selection.ids, ["a"])
    }

    func testSelectionActionsAndCopyText() {
        let mine = message("a", content: "uno", offset: 0)
        let theirs = message("b", from: "ana", content: "dos", offset: 10)
        let image = message("c", content: "", type: .image, offset: 20)
        let selection = V4MessageSelection(["c", "a", "b"])
        let ordered = selection.selected(in: [mine, theirs, image])
        XCTAssertEqual(ordered.map(\.id), ["a", "b", "c"])
        let copy: (ChatMessage) -> String? = { $0.content.isEmpty ? nil : $0.content }
        let actions = V4MessageSelection.actions(for: ordered, currentUserID: me, canForward: { _ in true }, copyText: copy)
        XCTAssertEqual(actions, .init(forward: true, copy: true, delete: true, recall: false), "含他人消息：可仅自己删除，不能撤回")
        XCTAssertEqual(V4MessageSelection.copyText(for: ordered, text: copy), "uno\n\ndos")

        let own = V4MessageSelection.actions(for: [mine, image], currentUserID: me, canForward: { $0.id != "c" }, copyText: copy)
        XCTAssertEqual(own, .init(forward: false, copy: true, delete: true, recall: true))
        let empty = V4MessageSelection.actions(for: [], currentUserID: me, canForward: { _ in true }, copyText: copy)
        XCTAssertEqual(empty, .init(forward: false, copy: false, delete: false))
        XCTAssertNil(V4MessageSelection.copyText(for: [image], text: copy))
        // 本地未发出：只有失败的可删除（丢弃）。
        XCTAssertTrue(V4MessageSelection.canDelete(message("local-1", status: .failed), currentUserID: me))
        XCTAssertFalse(V4MessageSelection.canDelete(message("local-2", status: .sending), currentUserID: me))
    }

    // MARK: 019 保留原文菜单

    func testRetainedOriginalOnlyOffersCopyTranslateAndDelete() {
        let deleted = ChatMessage(
            id: "r1", roomID: "room", senderID: "ana", senderName: "Ana", content: "hola",
            timestamp: Date(), isDeleted: true, meta: ChatMessageMeta(deletedReason: .recalled)
        )
        let revealed = deleted.revealedForRetention()
        XCTAssertTrue(revealed.isRetainedReveal)
        XCTAssertEqual(revealed.retainedLabel, .recalled)
        let items = V4MessageMenuBuilder.items(context(revealed, canRecallOthers: true))
        XCTAssertEqual(items, [.copy, .translate, .delete])
        XCTAssertFalse(V4MessageSelection.canRecall(revealed, currentUserID: me, canRecallOthers: true), "保留原文不能再撤回")
        // 已撤回占位：只有仅自己删除。
        XCTAssertEqual(V4MessageMenuBuilder.items(context(deleted)), [.delete])
    }

    // MARK: 转发选择

    func testForwardMultipleMessagesWithNoteToEachTargetInOrder() async {
        let api = ForwardRecorder()
        var notes: [String] = []
        var sent: [String] = []
        let controller = MessageForwardController(
            api: api,
            sourceRoomID: "src",
            messageIDs: ["m1", "m2"],
            messagePreview: "x",
            chats: [ChatSummary(roomID: "src", displayName: "S"), ChatSummary(roomID: "a", displayName: "A"), ChatSummary(roomID: "b", displayName: "B")],
            sendNote: { roomID, text, _ in
                notes.append("\(roomID):\(text)")
                return ChatMessage(id: "n-\(roomID)", roomID: roomID, senderID: "me", senderName: "me", content: text, timestamp: Date())
            },
            onSent: { sent.append($0.id) }
        )
        XCTAssertTrue(controller.supportsNote)
        XCTAssertEqual(controller.messageID, "m1")
        controller.toggleTarget("b")
        controller.toggleTarget("a")
        XCTAssertEqual(controller.selectedChats.map(\.roomID), ["a", "b"], "已选目标按列表顺序")
        controller.note = "  mira esto  "
        await controller.submit(token: "t")
        let calls = await api.calls
        XCTAssertEqual(calls, ["a:m1", "a:m2", "b:m1", "b:m2"])
        // 018 T036：每个（目标, 原消息）各带一个幂等键。
        let keys = await api.idempotencyKeys
        XCTAssertEqual(keys.count, 4)
        XCTAssertTrue(keys.allSatisfy { !$0.isEmpty })
        XCTAssertEqual(Set(keys).count, 4, "幂等键互不相同")
        XCTAssertEqual(notes, ["a:mira esto", "b:mira esto"])
        XCTAssertEqual(sent, ["f-a-m1", "f-a-m2", "n-a", "f-b-m1", "f-b-m2", "n-b"])
        XCTAssertEqual(controller.forwardedCount, 2)
        XCTAssertNil(controller.errorMessage)
    }

    func testForwardTargetFailsWhenAnyMessageFailsAndNoteIsOptional() async {
        let api = ForwardRecorder(failing: ["b:m2"])
        let controller = MessageForwardController(
            api: api, sourceRoomID: "src", messageIDs: ["m1", "m2"], messagePreview: "",
            chats: [ChatSummary(roomID: "a", displayName: "A"), ChatSummary(roomID: "b", displayName: "B")]
        )
        XCTAssertFalse(controller.supportsNote)
        controller.toggleTarget("a")
        controller.toggleTarget("b")
        controller.note = "ignored"
        await controller.submit(token: "t")
        XCTAssertEqual(controller.forwardedCount, 1)
        XCTAssertNotNil(controller.errorMessage)
        let calls = await api.calls
        XCTAssertEqual(calls, ["a:m1", "a:m2", "b:m1", "b:m2"])
    }

    // MARK: 置顶轮换

    func testPinnedCarouselCyclesFromNewestToOldest() {
        let pinned = ["p3", "p2", "p1"] // 控制器顺序：最近置顶在前
        var carousel = V4PinnedCarousel()
        XCTAssertEqual(carousel.current(in: pinned), "p3")
        XCTAssertEqual(carousel.title(count: 3), "Mensaje fijado 3/3")
        XCTAssertEqual(carousel.activeSegment(count: 3), 2)
        XCTAssertEqual(carousel.advance(in: pinned), "p3", "点一下先跳到当前这条")
        XCTAssertEqual(carousel.current(in: pinned), "p2")
        XCTAssertEqual(carousel.title(count: 3), "Mensaje fijado 2/3")
        XCTAssertEqual(carousel.advance(in: pinned), "p2")
        XCTAssertEqual(carousel.advance(in: pinned), "p1")
        XCTAssertEqual(carousel.current(in: pinned), "p3", "到最早后回到最新")
        // 列表缩短时不越界。
        _ = carousel.advance(in: pinned)
        _ = carousel.advance(in: pinned)
        XCTAssertEqual(carousel.current(in: ["only"]), "only")
        XCTAssertEqual(carousel.title(count: 1), "Mensaje fijado")
        XCTAssertNil(carousel.advance(in: [String]()))
        // 超过 4 条：最多 4 段，最新一条高亮最后一段。
        var many = V4PinnedCarousel()
        XCTAssertEqual(many.segmentCount(count: 6), 4)
        XCTAssertEqual(many.activeSegment(count: 6), 3)
        for _ in 0..<5 { _ = many.advance(in: Array(0..<6)) }
        XCTAssertEqual(many.ordinal(count: 6), 1)
        XCTAssertEqual(many.activeSegment(count: 6), 0)
        many.reset()
        XCTAssertEqual(many.ordinal(count: 6), 6)
    }

    // MARK: 会话内搜索

    func testSearchStateNavigatesFromNewestAndReportsStatus() {
        var state = V4ChatSearchState()
        XCTAssertEqual(state.status, .prompt)
        XCTAssertEqual(state.statusText, "Escribe una palabra para buscar mensajes")
        state.query = "pedido"
        XCTAssertEqual(state.status, .searching)
        state.apply(results: ["m9", "m5", "m5", "m1"], for: "pedido")
        XCTAssertEqual(state.resultIDs, ["m9", "m5", "m1"])
        XCTAssertEqual(state.currentID, "m9")
        XCTAssertEqual(state.statusText, "1 de 3")
        XCTAssertFalse(state.canGoNewer)
        XCTAssertEqual(state.goOlder(), "m5")
        XCTAssertEqual(state.goOlder(), "m1")
        XCTAssertNil(state.goOlder(), "最早一条后不再前进")
        XCTAssertEqual(state.statusText, "3 de 3")
        XCTAssertEqual(state.goNewer(), "m5")
        state.apply(results: [], for: "zzz")
        XCTAssertEqual(state.status, .none)
        XCTAssertEqual(state.statusText, "No hay mensajes que coincidan")
        XCTAssertNil(state.currentID)
        state.query = " "
        XCTAssertEqual(state.status, .prompt)
    }

    func testSearchHighlighterIgnoresCaseAndAccents() {
        let text = "Envío del PEDIDO, pedido #2 y envio"
        let pedido = V4SearchHighlighter.ranges(of: "pedido", in: text).map { String(text[$0]) }
        XCTAssertEqual(pedido, ["PEDIDO", "pedido"])
        let envio = V4SearchHighlighter.ranges(of: "envío", in: text).map { String(text[$0]) }
        XCTAssertEqual(envio, ["Envío", "envio"])
        XCTAssertTrue(V4SearchHighlighter.ranges(of: "  ", in: text).isEmpty)
        XCTAssertTrue(V4SearchHighlighter.ranges(of: "x", in: "").isEmpty)
    }

    // MARK: 已读详情

    func testReadRowsSortByReadTimeUseRemarkAndRespectHiddenAccount() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let now = base
        let readers = [
            MessageReadInfo(userID: "u2", username: "bob", nickname: "Bob", readAt: now.addingTimeInterval(-60)),
            MessageReadInfo(userID: "u1", username: "", nickname: "Ana", readAt: now.addingTimeInterval(-3600)),
            MessageReadInfo(userID: "u3", username: "carol", nickname: nil, readAt: nil),
            MessageReadInfo(userID: "u4", username: "dan", nickname: "Dan", readAt: now.addingTimeInterval(-86_400)),
        ]
        let members = [RoomMember(userID: "u2", username: "bob", nickname: "Bob", avatarObjectKey: "avatars/u2.png")]
        let rows = V4ReadsModel.readRows(readers: readers, members: members, remarks: ["u2": "Roberto (cliente)"], now: now, calendar: calendar)
        XCTAssertEqual(rows.map(\.userID), ["u4", "u1", "u2", "u3"], "先读的在前，没有时间的最后")
        let bob = rows[2]
        XCTAssertEqual(bob.name, "Roberto (cliente)")
        XCTAssertEqual(bob.originalName, "Bob")
        XCTAssertEqual(bob.subtitle, "@bob")
        XCTAssertEqual(bob.avatarObjectKey, "avatars/u2.png")
        XCTAssertEqual(bob.time, ChatPresentation.messageTime(now.addingTimeInterval(-60), calendar: calendar))
        XCTAssertNil(rows[1].subtitle, "群成员资料受限时不显示账号")
        XCTAssertNil(rows[1].originalName)
        XCTAssertEqual(rows[1].name, "Ana")
        XCTAssertEqual(rows[0].time?.hasPrefix(RedCodeL10n.string("chat_yesterday")), true)
        XCTAssertNil(rows[3].time)

        let unread = V4ReadsModel.unreadRows(
            members: [RoomMember(userID: "u5", username: "", nickname: nil)],
            remarks: [:]
        )
        XCTAssertEqual(unread.first?.name, GroupPolicy.memberPlaceholderName(userID: "u5"))
        XCTAssertNil(unread.first?.time)
    }

    func testReadsControllerGroupsReadAndUnreadForDetailPage() async {
        let api = ForwardRecorder(reads: [MessageReadInfo(userID: "u2", username: "bob", readAt: base)])
        let controller = MessageReadsController(
            api: api,
            loadMembers: { _, _ in
                [RoomMember(userID: "me", username: "me"), RoomMember(userID: "u2", username: "bob"), RoomMember(userID: "u3", username: "carol")]
            },
            roomID: "r", messageID: "m", senderID: "me"
        )
        await controller.refresh(token: "t")
        let read = V4ReadsModel.readRows(readers: controller.readUsers, members: controller.members, remarks: [:])
        let unread = V4ReadsModel.unreadRows(members: controller.unreadMembers, remarks: [:])
        XCTAssertEqual(read.map(\.userID), ["u2"])
        XCTAssertEqual(unread.map(\.userID), ["u3"], "发送者本人不算未读")
        XCTAssertEqual(RedCodeL10n.format("v4_reads_tab_read", read.count), "Leído 1")
    }

    /// 015 FR-013：名单受限（任何原因，含 not_sender 与未知原因）时不展示已读/未读成员，详情页显示“不可查看”。
    func testReadsControllerRestrictedListShowsUnavailableInsteadOfAllUnread() async {
        let roster: @Sendable (String, String) async throws -> [RoomMember] = { _, _ in
            [RoomMember(userID: "me", username: "me"), RoomMember(userID: "u2", username: "bob"), RoomMember(userID: "u3", username: "carol")]
        }
        for reason in [MessageReadList.reasonGroupTooLarge, MessageReadList.reasonMessageTooOld, MessageReadList.reasonNotSender, "future_reason", nil] {
            let api = ForwardRecorder(readList: .restrictedList(reason, memberLimit: 100, expireSeconds: 604_800))
            let controller = MessageReadsController(api: api, loadMembers: roster, roomID: "r", messageID: "m", senderID: "me")
            await controller.refresh(token: "t")
            XCTAssertTrue(controller.isRestricted, "reason=\(reason ?? "nil")")
            XCTAssertTrue(controller.readUsers.isEmpty)
            XCTAssertTrue(controller.unreadMembers.isEmpty, "受限时不能把全体成员列为未读")
            XCTAssertNil(controller.errorMessage)
            XCTAssertEqual(controller.restriction?.restrictedReason, reason)
        }

        // 不受限时照常；且受限状态在重新加载为不受限后清除。
        let open = MessageReadsController(api: ForwardRecorder(reads: [MessageReadInfo(userID: "u2", username: "bob")]), loadMembers: roster, roomID: "r", messageID: "m", senderID: "me")
        await open.refresh(token: "t")
        XCTAssertFalse(open.isRestricted)
        XCTAssertEqual(open.unreadMembers.map(\.userID), ["u3"])
    }

    func testRestrictedTextFollowsReason() {
        XCTAssertEqual(
            V4ReadsModel.restrictedText(.restrictedList(MessageReadList.reasonGroupTooLarge, memberLimit: 100)),
            RedCodeL10n.format("v4_reads_restricted_group_too_large", 100)
        )
        XCTAssertEqual(
            V4ReadsModel.restrictedText(.restrictedList(MessageReadList.reasonMessageTooOld, expireSeconds: 604_800)),
            RedCodeL10n.format("v4_reads_restricted_message_too_old", 7)
        )
        XCTAssertEqual(V4ReadsModel.restrictedText(.restrictedList(MessageReadList.reasonNotSender)), RedCodeL10n.string("v4_reads_restricted_not_sender"))
        XCTAssertEqual(V4ReadsModel.restrictedText(.restrictedList("future_reason")), RedCodeL10n.string("v4_reads_restricted_text"))
        XCTAssertEqual(V4ReadsModel.restrictedText(.restrictedList(nil)), RedCodeL10n.string("v4_reads_restricted_text"))
        XCTAssertTrue(RedCodeL10n.format("v4_reads_restricted_group_too_large", 100).contains("100"))
        XCTAssertNotEqual(RedCodeL10n.string("v4_reads_restricted_title"), "v4_reads_restricted_title")
    }

    /// 015 FR-013：`read_at_approximate` 的读者不显示具体时间（群聊行与私聊状态）。
    func testApproximateReadTimeIsHidden() {
        let approx = MessageReadInfo(userID: "u2", username: "bob", readAt: base, readAtApproximate: true)
        let exact = MessageReadInfo(userID: "u3", username: "carol", readAt: base)
        let rows = V4ReadsModel.readRows(readers: [approx, exact], members: [], remarks: [:], now: base)
        XCTAssertEqual(rows.map(\.userID), ["u2", "u3"])
        XCTAssertNil(rows[0].time)
        XCTAssertNotNil(rows[1].time)
        XCTAssertEqual(V4ReadsModel.privateStatus(message: message("m", status: .sent), readers: [approx], peerID: "u2"), .read(nil))
    }

    func testPrivateReadStatus() {
        let sent = message("m", status: .sent)
        let at = base
        XCTAssertEqual(
            V4ReadsModel.privateStatus(message: sent, readers: [MessageReadInfo(userID: "peer", username: "p", readAt: at)], peerID: "peer"),
            .read(at)
        )
        XCTAssertEqual(V4ReadsModel.privateStatus(message: sent, readers: [], peerID: "peer"), .delivered)
        XCTAssertEqual(V4ReadsModel.privateStatus(message: message("m", status: .read), readers: [], peerID: "peer"), .read(nil))
        XCTAssertEqual(V4ReadsModel.privateStatus(message: message("local-1", status: .sending), readers: [], peerID: "peer"), .sending)
        // 已读名单里只有别人（理论上不会）时不算对方已读。
        XCTAssertEqual(
            V4ReadsModel.privateStatus(message: sent, readers: [MessageReadInfo(userID: "x", username: "x")], peerID: "peer"),
            .delivered
        )
    }

    func testReadTimeLabel() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "UTC")!
        let now = calendar.date(from: DateComponents(year: 2026, month: 11, day: 20, hour: 16, minute: 0))!
        let today = calendar.date(from: DateComponents(year: 2026, month: 11, day: 20, hour: 9, minute: 6))!
        let yesterday = calendar.date(from: DateComponents(year: 2026, month: 11, day: 19, hour: 22, minute: 15))!
        let older = calendar.date(from: DateComponents(year: 2026, month: 11, day: 3, hour: 8, minute: 5))!
        XCTAssertEqual(V4ReadTime.label(today, now: now, calendar: calendar), "09:06")
        XCTAssertEqual(V4ReadTime.label(yesterday, now: now, calendar: calendar), "Ayer 22:15")
        XCTAssertEqual(V4ReadTime.label(older, now: now, calendar: calendar), "11-03 08:05")
    }
}

/// 转发 / 已读接口记录器：转发按“目标:原消息”记录，`failing` 里的组合抛 403。
private actor ForwardRecorder: ChatActionsAPIService {
    private(set) var calls: [String] = []
    private let failing: Set<String>
    private let reads: [MessageReadInfo]
    private let readList: MessageReadList?

    init(failing: Set<String> = [], reads: [MessageReadInfo] = [], readList: MessageReadList? = nil) {
        self.failing = failing
        self.reads = reads
        self.readList = readList
    }

    func fetchMessageReadList(roomID: String, messageID: String, token: String) async throws -> MessageReadList {
        readList ?? MessageReadList(readers: reads)
    }

    private(set) var idempotencyKeys: [String] = []

    func forwardMessage(targetRoomID: String, originalMessageID: String, idempotencyKey: String?, token: String) async throws -> ChatMessage {
        idempotencyKeys.append(idempotencyKey ?? "")
        return try await forwardMessage(targetRoomID: targetRoomID, originalMessageID: originalMessageID, token: token)
    }

    func forwardMessage(targetRoomID: String, originalMessageID: String, token: String) async throws -> ChatMessage {
        let key = "\(targetRoomID):\(originalMessageID)"
        calls.append(key)
        if failing.contains(key) { throw NetworkFailure(kind: .forbidden, message: "no", statusCode: 403) }
        return ChatMessage(id: "f-\(targetRoomID)-\(originalMessageID)", roomID: targetRoomID, senderID: "me", senderName: "me", content: "x", timestamp: Date())
    }

    func fetchMessageReads(roomID: String, messageID: String, token: String) async throws -> [MessageReadInfo] { reads }
    func editMessage(roomID: String, messageID: String, content: String, token: String) async throws -> ChatMessage {
        throw NetworkFailure(kind: .unknown, message: "unused")
    }
    func setMessageFavorite(roomID: String, messageID: String, favorite: Bool, token: String) async throws {}
    func fetchFavorites(limit: Int, offset: Int, token: String) async throws -> [FavoriteMessage] { [] }
    func searchSuggestions(prefix: String, token: String) async throws -> [String] { [] }
    func fetchTrendingKeywords(token: String) async throws -> [TrendingKeyword] { [] }

}
