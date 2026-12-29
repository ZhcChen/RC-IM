import XCTest
@testable import RedCodeFeatures
@testable import RedCodeNetworking
@testable import RedCodeStorage

/// v4 会话列表（011 T027）：会话行各状态、分组筛选与降级、标为未读 / 全部已读、本机归档记录、
/// 长按菜单、新建聊天目录，以及相关的实时事件。
@MainActor
final class V4ChatListTests: XCTestCase {
    private var calendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: "America/Mexico_City")!
        return calendar
    }

    /// 2026-11-20 16:00（周五）墨西哥城时间。
    private var now: Date {
        calendar.date(from: DateComponents(year: 2026, month: 11, day: 20, hour: 16, minute: 0))!
    }

    private func date(_ day: Int, _ hour: Int = 10, _ minute: Int = 0, month: Int = 11, year: Int = 2026) -> Date {
        calendar.date(from: DateComponents(year: year, month: month, day: day, hour: hour, minute: minute))!
    }

    private func context(
        currentUserID: String = "me",
        remarks: [String: String] = [:],
        profileAdminOnly: Bool = false
    ) -> V4ChatRowModel.Context {
        V4ChatRowModel.Context(
            currentUserID: currentUserID,
            remarks: remarks,
            profileAdminOnly: profileAdminOnly,
            now: now,
            calendar: calendar,
            locale: Locale(identifier: "es")
        )
    }

    private func preview(
        id: String = "m1",
        content: String = "hola",
        type: ChatMessageType = .text,
        senderID: String = "u2",
        username: String = "5215512340000",
        nickname: String? = "Ana"
    ) -> ChatMessagePreview {
        ChatMessagePreview(
            id: id, content: content, messageType: type, createdAt: nil,
            senderID: senderID, senderUsername: username, senderNickname: nickname
        )
    }

    private func chat(
        _ roomID: String = "r1",
        name: String = "Ana López",
        type: ChatType = .privateChat,
        unread: Int = 0,
        notification: Int = 0,
        muted: Bool = false,
        pinned: Bool = false,
        last: ChatMessagePreview? = nil,
        previewText: String? = nil,
        at: Date? = nil,
        friend: String? = nil,
        marked: Bool = false
    ) -> ChatSummary {
        ChatSummary(
            roomID: roomID,
            displayName: name,
            roomType: type,
            unreadCount: unread,
            notificationSettings: notification,
            isMuted: muted,
            isPinned: pinned,
            lastMessageID: last?.id,
            lastMessage: last,
            lastMessagePreview: previewText ?? last?.content ?? "",
            lastMessageAt: at,
            friendUserID: friend,
            markedUnread: marked
        )
    }

    override func setUp() async throws {
        RedCodeL10n.override = nil
    }

    // MARK: 会话行

    func testRowShowsTitleTimePreviewAndUnreadBadge() {
        let model = V4ChatRowModel(
            chat: chat(unread: 3, last: preview(content: "Número de guía: MX7781203"), at: date(20, 15, 51)),
            context: context()
        )
        XCTAssertEqual(model.title, "Ana López")
        XCTAssertEqual(model.time, "15:51")
        XCTAssertEqual(model.previewText, "Número de guía: MX7781203")
        XCTAssertNil(model.previewSender, "私聊不显示发送者前缀")
        XCTAssertNil(model.previewKind)
        XCTAssertFalse(model.previewIsPlaceholder)
        XCTAssertEqual(model.badge, .count("3"))
        XCTAssertFalse(model.badgeMuted)
        XCTAssertFalse(model.showsOutgoingTick)
        XCTAssertFalse(model.showsPinMark)
        XCTAssertFalse(model.showsMutedIcon)
    }

    func testRowTitlePrefersFriendRemarkAndFavoriteUsesFixedName() {
        let withRemark = V4ChatRowModel(
            chat: chat(name: "Ana", friend: "u2"),
            context: context(remarks: ["u2": "Clienta Ana (Monterrey)"])
        )
        XCTAssertEqual(withRemark.title, "Clienta Ana (Monterrey)", "好友备注优先")
        let blankRemark = V4ChatRowModel(chat: chat(name: "Ana", friend: "u2"), context: context(remarks: ["u2": "  "]))
        XCTAssertEqual(blankRemark.title, "Ana", "空白备注不算")
        let group = V4ChatRowModel(chat: chat(name: "Equipo", type: .group, friend: "u2"), context: context(remarks: ["u2": "X"]))
        XCTAssertEqual(group.title, "Equipo", "群名不受备注影响")
        let favorite = V4ChatRowModel(chat: chat(name: "收藏", type: .favorite), context: context())
        XCTAssertEqual(favorite.title, "Favoritos")
    }

    func testRowBadgeStates() {
        XCTAssertEqual(V4ChatRowModel(chat: chat(unread: 1_250), context: context()).badge, .count("999+"))
        XCTAssertNil(V4ChatRowModel(chat: chat(), context: context()).badge)

        let marked = V4ChatRowModel(chat: chat(marked: true), context: context())
        XCTAssertEqual(marked.badge, .marked, "手动标未读且没有未读消息：只显示圆点角标")
        let both = V4ChatRowModel(chat: chat(unread: 2, marked: true), context: context())
        XCTAssertEqual(both.badge, .count("2"), "有未读消息时显示数量")

        let mutedByFlag = V4ChatRowModel(chat: chat(unread: 5, muted: true), context: context())
        XCTAssertTrue(mutedByFlag.badgeMuted)
        XCTAssertTrue(mutedByFlag.showsMutedIcon)
        let mutedBySetting = V4ChatRowModel(chat: chat(unread: 5, notification: 2), context: context())
        XCTAssertTrue(mutedBySetting.badgeMuted, "通知设置为静音同样是灰底角标")
        let mentionsOnly = V4ChatRowModel(chat: chat(unread: 5, notification: 1), context: context())
        XCTAssertFalse(mentionsOnly.badgeMuted, "仅提及不算静音")
        XCTAssertFalse(mentionsOnly.showsMutedIcon)
    }

    func testRowPinMarkOnlyWithoutBadge() {
        XCTAssertTrue(V4ChatRowModel(chat: chat(pinned: true), context: context()).showsPinMark)
        let pinnedUnread = V4ChatRowModel(chat: chat(unread: 1, pinned: true), context: context())
        XCTAssertFalse(pinnedUnread.showsPinMark, "有未读角标时不显示置顶图标（同原型）")
        XCTAssertTrue(pinnedUnread.isPinned)
        XCTAssertFalse(V4ChatRowModel(chat: chat(pinned: true, marked: true), context: context()).showsPinMark)
    }

    func testRowOutgoingTickOnlyForOwnLatestMessage() {
        let own = V4ChatRowModel(chat: chat(last: preview(senderID: "me")), context: context())
        XCTAssertTrue(own.showsOutgoingTick)
        let other = V4ChatRowModel(chat: chat(last: preview(senderID: "u2")), context: context())
        XCTAssertFalse(other.showsOutgoingTick)
        // 预览对象与最新消息 ID 对不上（本地更新后的旧对象）时，不拿旧对象判断发送者。
        let stale = ChatSummary(
            roomID: "r1", displayName: "Ana", lastMessageID: "m9",
            lastMessage: preview(id: "m1", senderID: "me"), lastMessagePreview: "nuevo"
        )
        XCTAssertFalse(V4ChatRowModel(chat: stale, context: context()).showsOutgoingTick)
        XCTAssertFalse(V4ChatRowModel(chat: chat(last: preview(senderID: "me")), context: context(currentUserID: "")).showsOutgoingTick)
    }

    func testRowGroupPreviewSenderPrefixFollowsRemarkNicknameAndPrivacySwitch() {
        let groupChat = chat(name: "Equipo", type: .group, last: preview(senderID: "u2", nickname: "Ana"))
        XCTAssertEqual(V4ChatRowModel(chat: groupChat, context: context()).previewSender, "Ana")
        XCTAssertEqual(
            V4ChatRowModel(chat: groupChat, context: context(remarks: ["u2": "Clienta"])).previewSender,
            "Clienta",
            "好友备注优先"
        )

        let noNickname = chat(name: "Equipo", type: .group, last: preview(senderID: "u2", nickname: nil))
        XCTAssertEqual(V4ChatRowModel(chat: noNickname, context: context()).previewSender, "5215512340000")
        XCTAssertNil(
            V4ChatRowModel(chat: noNickname, context: context(profileAdminOnly: true)).previewSender,
            "开启「群成员资料仅群主/管理员可见」时昵称为空不回落账号"
        )
        XCTAssertEqual(
            V4ChatRowModel(chat: noNickname, context: context(remarks: ["u2": "Clienta"], profileAdminOnly: true)).previewSender,
            "Clienta",
            "备注是自己设的，开关开启时照常显示"
        )

        let own = chat(name: "Equipo", type: .group, last: preview(senderID: "me"))
        let ownModel = V4ChatRowModel(chat: own, context: context())
        XCTAssertEqual(ownModel.previewSender, "Tú", "群里自己发的显示“你:”（同原型）")
        XCTAssertTrue(ownModel.showsOutgoingTick)
        let ownPrivate = chat(name: "Ana", last: preview(senderID: "me"))
        XCTAssertNil(V4ChatRowModel(chat: ownPrivate, context: context()).previewSender, "私聊不带前缀")
        let system = chat(name: "Equipo", type: .group, last: preview(type: .system, senderID: "u2"))
        XCTAssertNil(V4ChatRowModel(chat: system, context: context()).previewSender)
    }

    func testRowPreviewKindIconsAndPlaceholderBrackets() {
        func model(_ type: ChatMessageType, _ text: String) -> V4ChatRowModel {
            V4ChatRowModel(chat: chat(last: preview(content: "", type: type), previewText: text), context: context())
        }
        let image = model(.image, "[图片]")
        XCTAssertEqual(image.previewKind, .image)
        XCTAssertEqual(image.previewText, "Imagen", "有类型图标时去掉占位文字的方括号")
        XCTAssertEqual(model(.audio, "[语音]").previewKind, .voice)
        XCTAssertEqual(model(.audio, "[语音]").previewText, "Voz")
        XCTAssertEqual(model(.video, "[视频]").previewKind, .video)
        XCTAssertEqual(model(.file, "[文件]").previewKind, .file)
        XCTAssertEqual(model(.file, "[文件]").previewText, "Archivo")

        let caption = V4ChatRowModel(
            chat: chat(last: preview(content: "Factura de noviembre", type: .image)),
            context: context()
        )
        XCTAssertEqual(caption.previewKind, .image)
        XCTAssertEqual(caption.previewText, "Factura de noviembre", "带说明的图片显示说明")

        XCTAssertNil(model(.text, "hola").previewKind)
        XCTAssertNil(model(.mixed, "[多媒体消息]").previewKind)
        XCTAssertEqual(model(.mixed, "[多媒体消息]").previewText, "[Contenido multimedia]", "没有类型图标时保留方括号")
    }

    func testRowUnsupportedLatestMessageShowsPlaceholder() {
        let model = V4ChatRowModel(
            chat: chat(last: preview(content: "", type: .unknown("hologram")), previewText: ChatSummary.unsupportedMessageToken),
            context: context()
        )
        XCTAssertNil(model.previewKind)
        XCTAssertFalse(model.previewText.isEmpty)
        XCTAssertFalse(RedCodeUserText.containsCJK(model.previewText), "占位文案已本地化")
    }

    func testRowEmptyConversationPlaceholder() {
        let model = V4ChatRowModel(chat: chat(), context: context())
        XCTAssertTrue(model.previewIsPlaceholder)
        XCTAssertEqual(model.previewText, "Aún no hay mensajes")
        XCTAssertEqual(model.time, "")
        XCTAssertNil(model.previewSender)
    }

    func testRowMentionMarkFollowsUnreadMentionCountNotPreviewText() {
        let mention = MentionAll.insertionText(languageCode: "es")
        var mentioned = chat(name: "Equipo", type: .group, unread: 2, last: preview(content: "hola"))
        mentioned.unreadMentionCount = 1
        XCTAssertTrue(V4ChatRowModel(chat: mentioned, context: context()).showsMention)

        // 预览里有 @所有人 但服务端没算出未读 @（已读 / 旧服务端）：不显示。
        let textOnly = chat(name: "Equipo", type: .group, unread: 2, last: preview(content: "\(mention) reunión a las 5"))
        XCTAssertFalse(V4ChatRowModel(chat: textOnly, context: context()).showsMention)

        var privateChat = chat(unread: 2, last: preview(content: "hola"))
        privateChat.unreadMentionCount = 1
        XCTAssertFalse(V4ChatRowModel(chat: privateChat, context: context()).showsMention, "私聊没有 @ 语义")
    }

    func testRowMentionMarkSitsBesideBadgeAndKeepsMutedBadgeGray() {
        var muted = chat(
            name: "Equipo", type: .group, unread: 4, notification: ChatNotificationMode.muted.wireValue, muted: true,
            last: preview(content: "hola")
        )
        muted.unreadMentionCount = 2
        let model = V4ChatRowModel(chat: muted, context: context())
        XCTAssertTrue(model.showsMention)
        XCTAssertEqual(model.badge, .count("4"), "未读数照常显示，在 @ 标记右侧")
        XCTAssertTrue(model.badgeMuted, "静音时未读数灰色；@ 标记不看 badgeMuted，保持强调色")

        // 置顶图标只在没有任何角标时显示：有 @ 标记时让位。
        var pinned = chat(name: "Equipo", type: .group, unread: 0, pinned: true, last: preview(content: "hola"))
        pinned.unreadMentionCount = 1   // 缓存 / 快照里 @ 数先于未读数到达的瞬间：只有 @ 标记、没有未读数
        XCTAssertFalse(V4ChatRowModel(chat: pinned, context: context()).showsPinMark)
        let pinnedQuiet = chat(name: "Equipo", type: .group, unread: 0, pinned: true, last: preview(content: "hola"))
        XCTAssertTrue(V4ChatRowModel(chat: pinnedQuiet, context: context()).showsPinMark)
    }

    func testListTimeLabels() {
        let locale = Locale(identifier: "es")
        func label(_ date: Date?) -> String {
            V4ChatListTime.label(date, now: now, calendar: calendar, locale: locale, yesterdayLabel: "Ayer")
        }
        XCTAssertEqual(label(date(20, 9, 5)), "09:05")
        XCTAssertEqual(label(date(19, 23, 59)), "Ayer")
        XCTAssertEqual(label(date(17, 8)), "mar", "近一周显示星期")
        XCTAssertEqual(label(date(14, 8)), "sáb")
        XCTAssertEqual(label(date(13, 8)), "13/11", "一周以前显示日期")
        XCTAssertEqual(label(date(30, 8, month: 12, year: 2025)), "30/12/25", "跨年带年份")
        XCTAssertEqual(label(nil), "")
        XCTAssertEqual(label(Date(timeIntervalSince1970: 0)), "")
    }

    // MARK: 分组筛选

    private var sampleChats: [ChatSummary] {
        [
            chat("fav", name: "收藏", type: .favorite),
            chat("p1", name: "Ana", unread: 2, friend: "u-ana"),
            chat("p2", name: "Carlos", friend: "u-carlos"),
            chat("p3", name: "Sofía", muted: true, friend: "u-sofia", marked: true),
            chat("g1", name: "Equipo", type: .group, unread: 5),
            chat("g2", name: "Promos", type: .group, notification: 2),
        ]
    }

    func testBuiltInFolders() {
        let chats = sampleChats
        XCTAssertEqual(V4ChatFolderFilter.builtIn.map(\.id), ["all", "unread", "private", "group"])
        XCTAssertEqual(V4ChatFolderFilter.builtIn.map(\.title), ["Todos", "No leídos", "Personales", "Grupos"])
        XCTAssertEqual(V4ChatFolderFilter.all.filter(chats).map(\.roomID), ["fav", "p1", "p2", "p3", "g1", "g2"])
        XCTAssertEqual(V4ChatFolderFilter.unread.filter(chats).map(\.roomID), ["p1", "p3", "g1"], "手动标未读也算未读")
        XCTAssertEqual(V4ChatFolderFilter.privateChats.filter(chats).map(\.roomID), ["p1", "p2", "p3"])
        XCTAssertEqual(V4ChatFolderFilter.groups.filter(chats).map(\.roomID), ["g1", "g2"])
    }

    func testFolderBadgesCountUnreadChatsAndSkipUnreadFolders() {
        let chats = sampleChats
        XCTAssertEqual(V4ChatFolderFilter.all.unreadBadgeCount(in: chats), 3)
        XCTAssertEqual(V4ChatFolderFilter.privateChats.unreadBadgeCount(in: chats), 2)
        XCTAssertEqual(V4ChatFolderFilter.groups.unreadBadgeCount(in: chats), 1)
        XCTAssertEqual(V4ChatFolderFilter.unread.unreadBadgeCount(in: chats), 0, "未读分组本身就是未读，不重复显示角标")
        let customUnread = V4ChatFolderFilter.custom(ChatFolder(id: "f", name: "Pendientes", excludeFlags: [.read]))
        XCTAssertTrue(customUnread.isUnreadKind)
        XCTAssertEqual(customUnread.unreadBadgeCount(in: chats), 0)
    }

    func testCustomFolderMatchingRules() {
        let chats = sampleChats
        func ids(_ folder: ChatFolder, remarks: [String: String] = [:]) -> [String] {
            V4ChatFolderFilter.custom(folder).filter(chats, remarks: remarks).map(\.roomID)
        }
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "P", includeTypes: [.privateChats])), ["p1", "p2", "p3"])
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "PG", includeTypes: [.privateChats, .groups])), ["p1", "p2", "p3", "g1", "g2"])
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "U", includeTypes: [.unread])), ["p1", "p3", "g1"])
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "M", includeTypes: [.muted])), ["p3", "g2"])
        XCTAssertEqual(
            ids(ChatFolder(id: "f", name: "Clientes", includeTypes: [.customers]), remarks: ["u-carlos": "Cliente VIP", "u-ana": " "]),
            ["p2"],
            "客户 = 设了好友备注的私聊"
        )
        // 指定会话 + 类型：任一命中即可。
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "X", includeTypes: [.groups], includeRoomIDs: ["p2"])), ["p2", "g1", "g2"])
        // 只指定会话。
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "X", includeRoomIDs: ["g2", "fav"])), ["fav", "g2"])
        // 排除条件先于包含条件。
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "X", includeTypes: [.privateChats, .groups], excludeFlags: [.muted])), ["p1", "p2", "g1"])
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "X", includeTypes: [.privateChats, .groups], excludeFlags: [.read])), ["p1", "p3", "g1"])
        XCTAssertEqual(
            ids(ChatFolder(id: "f", name: "X", includeTypes: [.groups], includeRoomIDs: ["p1"], excludeRoomIDs: ["g1", "p1"])),
            ["g2"],
            "排除的会话即使被指定包含也不出现"
        )
        // 没有任何包含条件：视为全部，只受排除条件约束。
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "Vacía")), ["fav", "p1", "p2", "p3", "g1", "g2"])
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "X", excludeFlags: [.read])), ["p1", "p3", "g1"])
        // 不认识的类型位不匹配任何会话。
        XCTAssertEqual(ids(ChatFolder(id: "f", name: "Futuro", includeTypes: ChatFolder.IncludeTypes(rawValue: 64))), [])
    }

    func testFolderListOrderAndDegradation() {
        let folders = [
            ChatFolder(id: "b", name: "Segunda", position: 1),
            ChatFolder(id: "x", name: "Borrada", position: 0, deletedAt: Date()),
            ChatFolder(id: "a", name: "Primera", emoji: "💼", position: 0),
        ]
        let supported = V4ChatFolderFilter.list(folders: folders, support: .supported)
        XCTAssertEqual(supported.map(\.id), ["all", "unread", "private", "group", "folder-a", "folder-b"])
        XCTAssertEqual(supported[4].title, "💼 Primera")
        // v3 服务端（新接口 404）或还没探测到：只有内置四项。
        XCTAssertEqual(V4ChatFolderFilter.list(folders: folders, support: .unsupported).map(\.id), ["all", "unread", "private", "group"])
        XCTAssertEqual(V4ChatFolderFilter.list(folders: folders, support: .unknown).map(\.id), ["all", "unread", "private", "group"])
    }

    func testFolderMergeAppliesChangesDeletesAndKeepsNewerVersion() {
        let t0 = Date(timeIntervalSince1970: 1_000)
        let current = [
            ChatFolder(id: "a", name: "A", position: 0, updatedAt: t0),
            ChatFolder(id: "b", name: "B", position: 1, updatedAt: t0),
        ]
        let merged = V4ChatFolderFilter.merging(current, changes: [
            ChatFolder(id: "a", name: "A2", position: 2, updatedAt: t0.addingTimeInterval(10)),
            ChatFolder(id: "b", name: "B", position: 1, updatedAt: t0.addingTimeInterval(10), deletedAt: t0.addingTimeInterval(10)),
            ChatFolder(id: "c", name: "C", position: 0, updatedAt: t0.addingTimeInterval(5)),
        ])
        XCTAssertEqual(merged.map(\.id), ["c", "a"], "软删除的移除，其余按 position 排序")
        XCTAssertEqual(merged.last?.name, "A2")

        let stale = V4ChatFolderFilter.merging(merged, changes: [ChatFolder(id: "a", name: "Vieja", position: 9, updatedAt: t0)])
        XCTAssertEqual(stale.first { $0.id == "a" }?.name, "A2", "比本地旧的变更忽略（最后写入为准）")
    }

    // MARK: 长按菜单

    func testMenuEntriesFollowPrototypeOrderAndServerSupport() {
        let plain = chat()
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: plain, canPinOrMute: true, canMarkUnread: true),
            [.pin, .mute, .markUnread, .archive, .delete]
        )
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: plain, canPinOrMute: true, canMarkUnread: false),
            [.pin, .mute, .archive, .delete],
            "v3 服务端：隐藏「标为未读」"
        )
        let busy = chat(unread: 3, muted: true, pinned: true)
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: busy, canPinOrMute: true, canMarkUnread: false),
            [.unpin, .unmute, .markRead, .archive, .delete],
            "有未读消息时「标为已读」在 v3 服务端也可用"
        )
        let markedOnly = chat(marked: true)
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: markedOnly, canPinOrMute: true, canMarkUnread: true),
            [.pin, .mute, .markRead, .archive, .delete]
        )
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: plain, canPinOrMute: false, canMarkUnread: true),
            [.markUnread, .archive, .delete],
            "没有房间接口时不显示置顶与静音"
        )
        XCTAssertEqual(V4ChatMenuEntry.entries(for: chat(type: .favorite), canPinOrMute: true, canMarkUnread: true), [])
        let mentionsOnly = chat(type: .group, notification: 1)
        XCTAssertEqual(
            V4ChatMenuEntry.entries(for: mentionsOnly, canPinOrMute: true, canMarkUnread: false).prefix(2),
            [.pin, .unmute],
            "仅提及也属于改过通知方式，入口为恢复通知"
        )
    }

    func testMenuEntriesHaveLocalizedTitlesAndKnownIcons() {
        let all: [V4ChatMenuEntry] = [.pin, .unpin, .mute, .unmute, .markRead, .markUnread, .archive, .delete]
        for entry in all {
            XCTAssertNotNil(V4IconPaths.all[entry.iconName], "缺少图标 \(entry.iconName)")
            XCTAssertNotEqual(entry.title, entry.titleKey, "\(entry.titleKey) 没有文案")
            XCTAssertFalse(RedCodeUserText.containsCJK(entry.title))
        }
    }

    // MARK: 控制器：分组读取与降级

    private func makeController(
        chats: [ChatSummary] = [],
        v4: V4StubAPI? = V4StubAPI(),
        api: V4StubChatAPI? = nil,
        archived: V4ArchivedChatsStore? = nil
    ) throws -> (ChatListController, V4StubChatAPI) {
        let api = api ?? V4StubChatAPI(chats: chats)
        let controller = ChatListController(
            api: api,
            cacheStore: GRDBChatSummaryCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true)),
            v4API: v4,
            archivedStore: archived
        )
        return (controller, api)
    }

    func testRefreshFoldersLoadsFullThenIncremental() async throws {
        let v4 = V4StubAPI()
        await v4.enqueueFolders(.success(ChatFoldersPage(
            folders: [ChatFolder(id: "b", name: "B", position: 1), ChatFolder(id: "a", name: "A", position: 0)],
            serverTime: "T1"
        )))
        await v4.enqueueFolders(.success(ChatFoldersPage(
            folders: [
                ChatFolder(id: "a", name: "A", position: 0, deletedAt: Date()),
                ChatFolder(id: "c", name: "C", position: 5),
            ],
            serverTime: "T2"
        )))
        let (controller, _) = try makeController(v4: v4)
        XCTAssertEqual(controller.v4Support, .unknown)
        XCTAssertFalse(controller.canMarkUnread, "探测到支持之前不显示「标为未读」")

        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.v4Support, .supported)
        XCTAssertEqual(controller.folders.map(\.id), ["a", "b"])
        XCTAssertTrue(controller.canMarkUnread)

        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.folders.map(\.id), ["b", "c"], "增量结果按 id 合并，软删除的移除")
        let sinces = await v4.folderSinces
        XCTAssertEqual(sinces, [nil, "T1"], "第二次带上一次的 server_time")
    }

    func testRefreshFoldersDegradesOnV3ServerAndKeepsStateOnNetworkError() async throws {
        let v4 = V4StubAPI()
        await v4.enqueueFolders(.success(ChatFoldersPage(folders: [ChatFolder(id: "a", name: "A")], serverTime: "T1")))
        await v4.enqueueFolders(.failure(NetworkFailure(kind: .offline, message: "sin red")))
        await v4.enqueueFolders(.failure(NetworkFailure.http(statusCode: 404, message: "Not Found")))
        let (controller, _) = try makeController(v4: v4)

        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.folders.map(\.id), ["a"])

        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.v4Support, .supported, "断网不改变已知状态")
        XCTAssertEqual(controller.folders.map(\.id), ["a"])
        XCTAssertNil(controller.errorMessage, "分组探测失败不打扰用户")

        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.v4Support, .unsupported, "404：服务端是 v3")
        XCTAssertTrue(controller.folders.isEmpty)
        XCTAssertFalse(controller.canMarkUnread)
        XCTAssertEqual(
            V4ChatFolderFilter.list(folders: controller.folders, support: controller.v4Support).map(\.id),
            ["all", "unread", "private", "group"]
        )
    }

    func testControllerWithoutV4APIIsUnsupported() async throws {
        let (controller, _) = try makeController(v4: nil)
        await controller.refreshFolders(token: "tok")
        XCTAssertEqual(controller.v4Support, .unsupported)
        XCTAssertFalse(controller.canMarkUnread)
    }

    func testFoldersWebSocketUpdateMergesByID() throws {
        let (controller, _) = try makeController()
        controller.applyFoldersUpdate([ChatFolder(id: "a", name: "A", position: 1), ChatFolder(id: "b", name: "B", position: 0)])
        XCTAssertEqual(controller.folders.map(\.id), ["b", "a"])
        XCTAssertEqual(controller.v4Support, .supported, "收到分组推送说明服务端支持")
        controller.applyFoldersUpdate([ChatFolder(id: "b", name: "B", position: 0, deletedAt: Date())])
        XCTAssertEqual(controller.folders.map(\.id), ["a"])
        controller.applyFoldersUpdate([])
        XCTAssertEqual(controller.folders.map(\.id), ["a"])
    }

    // MARK: 控制器：标为未读 / 已读

    func testSetMarkedUnreadIsOptimisticAndCallsServer() async throws {
        let v4 = V4StubAPI()
        let (controller, _) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("r1"))
        await controller.refreshFolders(token: "tok")

        try await controller.setMarkedUnread(roomID: "r1", marked: true, token: "tok")
        XCTAssertEqual(controller.chats.first?.markedUnread, true)
        XCTAssertEqual(controller.chats.first?.unreadCount, 0, "标记不改变未读数")
        try await controller.setMarkedUnread(roomID: "r1", marked: true, token: "tok")
        try await controller.setMarkedUnread(roomID: "r1", marked: false, token: "tok")
        XCTAssertEqual(controller.chats.first?.markedUnread, false)
        let calls = await v4.markedCalls
        XCTAssertEqual(calls, [V4StubAPI.Marked(roomID: "r1", marked: true), V4StubAPI.Marked(roomID: "r1", marked: false)], "状态没变时不重复请求")
    }

    func testSetMarkedUnreadRollsBackOnFailureAndDegradesOn404() async throws {
        let v4 = V4StubAPI()
        let (controller, _) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("r1"))
        await controller.refreshFolders(token: "tok")

        await v4.setMarkedError(NetworkFailure(kind: .server, message: "boom", statusCode: 500))
        do {
            try await controller.setMarkedUnread(roomID: "r1", marked: true, token: "tok")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(controller.chats.first?.markedUnread, false, "失败回滚")
        XCTAssertNotNil(controller.errorMessage)
        XCTAssertEqual(controller.v4Support, .supported)

        await v4.setMarkedError(NetworkFailure.http(statusCode: 404, message: "Not Found"))
        do {
            try await controller.setMarkedUnread(roomID: "r1", marked: true, token: "tok")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(controller.chats.first?.markedUnread, false)
        XCTAssertEqual(controller.v4Support, .unsupported, "接口不存在：降级并隐藏入口")
        XCTAssertFalse(controller.canMarkUnread)
    }

    func testMarkChatReadReportsLatestMessageOrClearsMark() async throws {
        let v4 = V4StubAPI()
        let (controller, api) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("unread", unread: 4, last: preview(id: "m9"), at: date(20, 12), marked: true))
        try controller.upsertChatSummary(chat("marked", at: date(20, 11), marked: true))
        try controller.upsertChatSummary(chat("read", at: date(20, 10)))
        await controller.refreshFolders(token: "tok")

        try await controller.markChatRead(roomID: "unread", token: "tok")
        try await controller.markChatRead(roomID: "marked", token: "tok")
        try await controller.markChatRead(roomID: "read", token: "tok")

        XCTAssertTrue(controller.chats.allSatisfy { !$0.isUnreadForList })
        let reads = await api.readCalls
        XCTAssertEqual(reads, [V4StubChatAPI.Read(roomID: "unread", messageID: "m9")], "有未读消息：沿用现有已读上报（服务端顺带清标记）")
        let marks = await v4.markedCalls
        XCTAssertEqual(marks, [V4StubAPI.Marked(roomID: "marked", marked: false)], "只有手动标记：取消标记")
    }

    /// macOS T100：已归档会话右键菜单（通知、标已读 / 未读）作用于服务端已归档列表里的会话，不把它放回会话列表。
    func testArchivedChatFlagsUpdateServerArchivedList() async throws {
        let v4 = V4StubAPI()
        let (controller, api) = try makeController(v4: v4)
        await controller.refreshFolders(token: "tok")
        let gaps = FakeGapsAPI()
        await gaps.setArchived([
            chat("a1", type: .group, unread: 3, last: preview(id: "m5"), at: date(20, 12)),
            chat("a2", at: date(20, 11)),
        ])
        controller.messagingGapsAPI = gaps
        await controller.refreshArchivedChats(token: "tok")
        let rooms = GroupRoomStub()

        try await controller.setNotificationMode(roomID: "a1", mode: .muted, using: rooms, token: "tok")
        try await controller.markChatRead(roomID: "a1", token: "tok")
        try await controller.setMarkedUnread(roomID: "a2", marked: true, token: "tok")

        XCTAssertTrue(controller.chats.isEmpty, "已归档会话不回到会话列表")
        let archived = controller.serverArchivedChats ?? []
        XCTAssertEqual(archived.first { $0.roomID == "a1" }?.notificationMode, .muted)
        XCTAssertEqual(archived.first { $0.roomID == "a1" }?.unreadCount, 0)
        XCTAssertEqual(archived.first { $0.roomID == "a2" }?.markedUnread, true)
        let reads = await api.readCalls
        XCTAssertEqual(reads, [V4StubChatAPI.Read(roomID: "a1", messageID: "m5")])
        let marks = await v4.markedCalls
        XCTAssertEqual(marks, [V4StubAPI.Marked(roomID: "a2", marked: true)])

        // 不在会话列表也不在已归档里：不发请求。
        try await controller.setMarkedUnread(roomID: "missing", marked: true, token: "tok")
        let after = await v4.markedCalls
        XCTAssertEqual(after.count, 1)
    }

    /// 旧服务端（没有 `GET /chats/archived`）：本机归档记录保存归档时的通知 / 未读状态，右键菜单改的是记录并持久化。
    func testArchivedLocalRecordKeepsStateAndAcceptsMenuActions() async throws {
        let suite = "v4-archived-state-\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let store = V4ArchivedChatsStore(defaults: defaults)
        let v4 = V4StubAPI()
        let (controller, api) = try makeController(v4: v4, archived: store)
        await controller.refreshFolders(token: "tok")
        controller.loadArchivedChats(ownerID: "me")
        try controller.upsertChatSummary(chat("r1", unread: 2, last: preview(id: "m7"), at: date(20, 12)))
        try await controller.archiveChat(roomID: "r1", token: "tok")
        XCTAssertNil(controller.serverArchivedChats)
        XCTAssertEqual(controller.archivedSummaries.first?.unreadCount, 2, "记录保存归档时的未读")

        let rooms = GroupRoomStub()
        try await controller.setNotificationMode(roomID: "r1", mode: .muted, using: rooms, token: "tok")
        try await controller.markChatRead(roomID: "r1", token: "tok")
        try await controller.setMarkedUnread(roomID: "r1", marked: true, token: "tok")

        XCTAssertTrue(controller.chats.isEmpty)
        let record = try XCTUnwrap(controller.archivedSummaries.first)
        XCTAssertEqual(record.notificationMode, .muted)
        XCTAssertEqual(record.unreadCount, 0)
        XCTAssertTrue(record.markedUnread)
        let reads = await api.readCalls
        XCTAssertEqual(reads, [V4StubChatAPI.Read(roomID: "r1", messageID: "m7")])
        let reloaded = store.load(userID: "me")
        XCTAssertEqual(reloaded.first?.summary.notificationMode, .muted, "改动持久化")

        // 旧版本写入的记录（没有状态字段）照常解码。
        let legacy = #"[{"roomID":"r9","displayName":"Old","roomType":"private","archivedAt":0}]"#
        let decoded = try JSONDecoder().decode([V4ArchivedChat].self, from: Data(legacy.utf8))
        XCTAssertEqual(decoded.first?.summary.notificationMode, .all)
        XCTAssertEqual(decoded.first?.summary.unreadCount, 0)
    }

    func testMarkChatReadRollsBackOnFailure() async throws {
        let api = V4StubChatAPI()
        await api.setReadError(NetworkFailure(kind: .offline, message: "sin red"))
        let (controller, _) = try makeController(api: api)
        try controller.upsertChatSummary(chat("r1", unread: 4, last: preview(id: "m9")))
        do {
            try await controller.markChatRead(roomID: "r1", token: "tok")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(controller.chats.first?.unreadCount, 4)
        XCTAssertNotNil(controller.errorMessage)
    }

    func testMarkAllReadUsesSingleRequestOnV4Server() async throws {
        let v4 = V4StubAPI()
        let (controller, api) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("a", unread: 4, last: preview(id: "m1"), at: date(20, 12)))
        try controller.upsertChatSummary(chat("b", at: date(20, 11), marked: true))
        try controller.upsertChatSummary(chat("c", at: date(20, 10)))

        let count = try await controller.markAllRead(token: "tok")
        XCTAssertEqual(count, 2)
        XCTAssertTrue(controller.chats.allSatisfy { !$0.isUnreadForList })
        let readAll = await v4.readAllCount
        XCTAssertEqual(readAll, 1)
        let reads = await api.readCalls
        XCTAssertTrue(reads.isEmpty, "v4 服务端一次请求完成，不再逐个上报")
        XCTAssertEqual(controller.v4Support, .supported)
    }

    func testMarkAllReadFallsBackToPerRoomReportsOnV3Server() async throws {
        let v4 = V4StubAPI()
        // v3 的 `/rooms/{room_id}` 没有 POST，`POST /rooms/read-all` 得到 405。
        await v4.setReadAllError(NetworkFailure.http(statusCode: 405, message: "Method Not Allowed"))
        let (controller, api) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("a", unread: 4, last: preview(id: "m1"), at: date(20, 12)))
        try controller.upsertChatSummary(chat("b", unread: 1, last: preview(id: "m2"), at: date(20, 11)))
        try controller.upsertChatSummary(chat("c", at: date(20, 10)))

        let count = try await controller.markAllRead(token: "tok")
        XCTAssertEqual(count, 2)
        XCTAssertTrue(controller.chats.allSatisfy { $0.unreadCount == 0 })
        let reads = await api.readCalls
        XCTAssertEqual(Set(reads), [V4StubChatAPI.Read(roomID: "a", messageID: "m1"), V4StubChatAPI.Read(roomID: "b", messageID: "m2")])
        XCTAssertEqual(controller.v4Support, .unsupported)

        // 已知不支持后不再尝试新接口。
        try controller.upsertChatSummary(chat("a", unread: 1, last: preview(id: "m3"), at: date(20, 13)))
        _ = try await controller.markAllRead(token: "tok")
        let readAll = await v4.readAllCount
        XCTAssertEqual(readAll, 1)
    }

    func testMarkAllReadKeepsStateOnServerError() async throws {
        let v4 = V4StubAPI()
        await v4.setReadAllError(NetworkFailure(kind: .server, message: "boom", statusCode: 500))
        let (controller, api) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("a", unread: 4, last: preview(id: "m1")))
        do {
            _ = try await controller.markAllRead(token: "tok")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(controller.chats.first?.unreadCount, 4, "服务端出错不是“接口不存在”，不降级、不改本地状态")
        let reads = await api.readCalls
        XCTAssertTrue(reads.isEmpty)
        XCTAssertNotNil(controller.errorMessage)
    }

    func testMarkAllReadWithNothingUnreadDoesNothing() async throws {
        let v4 = V4StubAPI()
        let (controller, _) = try makeController(v4: v4)
        try controller.upsertChatSummary(chat("a"))
        let count = try await controller.markAllRead(token: "tok")
        XCTAssertEqual(count, 0)
        let readAll = await v4.readAllCount
        XCTAssertEqual(readAll, 0)
    }

    func testMarkedUnreadWebSocketUpdateAndReadAll() throws {
        let (controller, _) = try makeController()
        try controller.upsertChatSummary(chat("a", unread: 4, at: date(20, 12)))
        try controller.upsertChatSummary(chat("b", at: date(20, 11)))
        try controller.upsertChatSummary(chat("c", at: date(20, 10)))

        try controller.applyMarkedUnreadUpdate(roomIDs: ["b", "zzz"], marked: true, readAll: false)
        XCTAssertEqual(controller.chats.filter(\.markedUnread).map(\.roomID), ["b"])
        XCTAssertEqual(controller.chats.first { $0.roomID == "a" }?.unreadCount, 4, "标记推送不动未读数")

        try controller.applyMarkedUnreadUpdate(roomIDs: ["b"], marked: false, readAll: false)
        XCTAssertTrue(controller.chats.allSatisfy { !$0.markedUnread })

        try controller.applyMarkedUnreadUpdate(roomIDs: ["b"], marked: true, readAll: false)
        try controller.applyMarkedUnreadUpdate(roomIDs: ["b"], marked: false, readAll: true)
        XCTAssertTrue(controller.chats.allSatisfy { !$0.isUnreadForList }, "全部已读：未读与标记一起清零")
    }

    func testOwnReadReceiptClearsMarkedUnread() throws {
        let (controller, _) = try makeController()
        try controller.upsertChatSummary(chat("a", unread: 4, marked: true))
        try controller.applyMessageRead(roomID: "a", readerID: "other", currentUserID: "me")
        XCTAssertEqual(controller.chats.first?.markedUnread, true, "别人读了不影响自己的标记")
        try controller.applyMessageRead(roomID: "a", readerID: "me", currentUserID: "me")
        XCTAssertEqual(controller.chats.first?.unreadCount, 0)
        XCTAssertEqual(controller.chats.first?.markedUnread, false, "自己读了该会话：服务端同时清除标记")
    }

    func testIncomingMessageRefreshesPreviewObjectAndKeepsMark() throws {
        let (controller, _) = try makeController()
        try controller.upsertChatSummary(chat("g", name: "Equipo", type: .group, last: preview(id: "old", senderID: "me"), marked: true))
        let raw = ChatMessageRawPayload(json: .object([
            "id": .string("m2"), "sender_nickname": .string("Beto"), "sender_username": .string("5215500001111"),
        ]))
        let incoming = ChatMessage(
            id: "m2", roomID: "g", senderID: "u3", senderName: "Beto", content: "listo",
            timestamp: date(20, 15), rawPayload: raw
        )
        try controller.applyIncomingMessage(incoming, currentUserID: "me")

        let updated = try XCTUnwrap(controller.chats.first)
        XCTAssertEqual(updated.lastMessage?.id, "m2", "预览对象跟着最新消息换掉")
        XCTAssertEqual(updated.lastMessage?.senderID, "u3")
        XCTAssertEqual(updated.lastMessage?.senderNickname, "Beto")
        XCTAssertTrue(updated.markedUnread, "本地更新不丢手动标记")
        let model = V4ChatRowModel(chat: updated, context: context())
        XCTAssertEqual(model.previewSender, "Beto")
        XCTAssertFalse(model.showsOutgoingTick)

        // 没有原始 JSON 的消息只知道合并后的名字：按账号处理，开关开启时不展示。
        let noRaw = ChatMessage(id: "m3", roomID: "g", senderID: "u4", senderName: "5215500002222", content: "ok", timestamp: date(20, 16))
        try controller.applyIncomingMessage(noRaw, currentUserID: "me")
        let latest = try XCTUnwrap(controller.chats.first)
        XCTAssertNil(V4ChatRowModel(chat: latest, context: context(profileAdminOnly: true)).previewSender)
        XCTAssertEqual(V4ChatRowModel(chat: latest, context: context()).previewSender, "5215500002222")
    }

    // MARK: 控制器：本机归档记录

    private func makeDefaults() -> UserDefaults {
        let name = UserDefaults.testSuiteName("v4-chat-list-tests-")
        let defaults = UserDefaults(suiteName: name)!
        addTeardownBlock { UserDefaults.removeTestSuite(name) }
        return defaults
    }

    func testArchiveRecordsLocallyPerAccountAndRestores() async throws {
        let defaults = makeDefaults()
        let (controller, api) = try makeController(archived: V4ArchivedChatsStore(defaults: defaults))
        controller.loadArchivedChats(ownerID: "me")
        try controller.upsertChatSummary(chat("r1", name: "Pedro", last: preview(content: "secreto"), at: date(20, 12), friend: "u5"))
        try controller.upsertChatSummary(chat("fav", name: "收藏", type: .favorite))

        try await controller.archiveChat(roomID: "r1", token: "tok")
        XCTAssertEqual(controller.chats.map(\.roomID), ["fav"])
        XCTAssertEqual(controller.archivedChats.map(\.roomID), ["r1"])
        XCTAssertEqual(controller.archivedChats.first?.displayName, "Pedro")
        let deletes = await api.deleteCalls
        XCTAssertEqual(deletes, ["r1"], "归档沿用 DELETE /chats/{id}")

        // 只存定位与名称，不存消息预览。
        let stored = try XCTUnwrap(defaults.data(forKey: V4ArchivedChatsStore.keyPrefix + "me"))
        XCTAssertFalse(String(decoding: stored, as: UTF8.self).contains("secreto"))

        // 另一个账号看不到；同一账号重新登录后还在。
        let (other, _) = try makeController(archived: V4ArchivedChatsStore(defaults: defaults))
        other.loadArchivedChats(ownerID: "someone-else")
        XCTAssertTrue(other.archivedChats.isEmpty)
        let (again, _) = try makeController(archived: V4ArchivedChatsStore(defaults: defaults))
        again.loadArchivedChats(ownerID: "me")
        XCTAssertEqual(again.archivedChats.map(\.roomID), ["r1"])

        let conversation = V4StubConversationAPI()
        try await controller.restoreArchivedChat(roomID: "r1", using: conversation, token: "tok")
        XCTAssertTrue(controller.archivedChats.isEmpty)
        XCTAssertNil(controller.archivedChat)
        XCTAssertTrue(controller.chats.contains { $0.roomID == "r1" })
        XCTAssertEqual(controller.chats.first { $0.roomID == "r1" }?.friendUserID, "u5")
        let restored = await conversation.restored
        XCTAssertEqual(restored, ["r1"])
        XCTAssertNil(defaults.data(forKey: V4ArchivedChatsStore.keyPrefix + "me"), "记录清空后不留空数据")
    }

    func testArchivedRecordDisappearsWhenChatReturnsToList() async throws {
        let defaults = makeDefaults()
        let api = V4StubChatAPI(chats: [chat("r1", name: "Pedro", unread: 1, last: preview(id: "m5"), at: date(20, 15))])
        let (controller, _) = try makeController(api: api, archived: V4ArchivedChatsStore(defaults: defaults))
        controller.loadArchivedChats(ownerID: "me")
        try controller.upsertChatSummary(chat("r1", name: "Pedro"))
        try await controller.archiveChat(roomID: "r1", token: "tok")
        XCTAssertEqual(controller.archivedChats.count, 1)

        // 服务端因新消息把会话放回列表。
        try await controller.refreshChats(token: "tok")
        XCTAssertEqual(controller.chats.map(\.roomID), ["r1"])
        XCTAssertTrue(controller.archivedChats.isEmpty)
    }

    func testRestoreFailureKeepsRecordAndRemoveRecordIsLocalOnly() async throws {
        let (controller, api) = try makeController(archived: V4ArchivedChatsStore(defaults: makeDefaults()))
        controller.loadArchivedChats(ownerID: "me")
        try controller.upsertChatSummary(chat("r1", name: "Pedro"))
        try await controller.archiveChat(roomID: "r1", token: "tok")

        let failing = V4StubConversationAPI(error: NetworkFailure(kind: .offline, message: "sin red"))
        do {
            try await controller.restoreArchivedChat(roomID: "r1", using: failing, token: "tok")
            XCTFail("应抛错")
        } catch {}
        XCTAssertEqual(controller.archivedChats.map(\.roomID), ["r1"], "恢复失败保留记录以便重试")
        XCTAssertNotNil(controller.errorMessage)

        controller.removeArchivedRecord(roomID: "r1")
        XCTAssertTrue(controller.archivedChats.isEmpty)
        let deletes = await api.deleteCalls
        XCTAssertEqual(deletes, ["r1"], "从归档页删除不再请求服务端（会话已是归档状态）")
    }

    func testFavoriteIsNeverRecordedAsArchivedAndStoreIsOptional() async throws {
        let (withStore, _) = try makeController(archived: V4ArchivedChatsStore(defaults: makeDefaults()))
        withStore.loadArchivedChats(ownerID: "me")
        try withStore.upsertChatSummary(chat("fav", name: "收藏", type: .favorite))
        try await withStore.archiveChat(roomID: "fav", token: "tok")
        XCTAssertTrue(withStore.archivedChats.isEmpty)

        let (withoutStore, _) = try makeController(archived: nil)
        withoutStore.loadArchivedChats(ownerID: "me")
        try withoutStore.upsertChatSummary(chat("r1"))
        try await withoutStore.archiveChat(roomID: "r1", token: "tok")
        XCTAssertTrue(withoutStore.archivedChats.isEmpty)
        XCTAssertEqual(withoutStore.archivedChat?.roomID, "r1", "原有的撤销状态不受影响")
    }

    func testArchivedRowModelShowsNameAndArchiveDate() {
        let archived = V4ArchivedChat(chat: chat("r1", name: "Pedro", friend: "u5"), archivedAt: date(19, 9))
        let model = V4ChatRowModel.archived(archived, context: context(remarks: ["u5": "Don Pedro"]))
        XCTAssertEqual(model.title, "Don Pedro")
        XCTAssertEqual(model.time, "Ayer")
        XCTAssertNil(model.badge)
        XCTAssertEqual(archived.summary.roomID, "r1")
        XCTAssertEqual(archived.summary.roomType, .privateChat)
        XCTAssertEqual(archived.summary.friendUserID, "u5")
    }

    // MARK: 实时事件

    func testRealtimeEventsUpdateFoldersAndMarks() async throws {
        let v4 = V4StubAPI()
        await v4.enqueueFolders(.success(ChatFoldersPage(folders: [ChatFolder(id: "a", name: "A")], serverTime: "T1")))
        let (list, _) = try makeController(v4: v4)
        try list.upsertChatSummary(chat("r1", unread: 2))
        try list.upsertChatSummary(chat("r2"))
        let socket = V4StubWebSocket()
        let realtime = ChatRealtimeController(
            webSocket: socket,
            listController: list,
            messageCacheStore: GRDBMessageCacheStore(database: try RedCodeDatabase.makeDatabase(inMemory: true))
        )
        await realtime.start(token: "tok", currentUserID: "me")

        // 连上（含重连）后补拉分组。
        await socket.emit(WebSocketServerEvent(type: "authed", fields: ["user_id": .string("me")]))
        try await v4WaitUntil { list.folders.map(\.id) == ["a"] }

        await socket.emit(WebSocketServerEvent(type: "chat_folders_update", fields: [
            "folders": .array([
                .object(["id": .string("b"), "name": .string("B"), "position": .number(3), "include_types": .number(2)]),
                .object(["name": .string("sin id")]),
            ]),
        ]))
        try await v4WaitUntil { list.folders.map(\.id) == ["a", "b"] }
        XCTAssertEqual(list.folders.last?.includeTypes, [.groups])

        await socket.emit(WebSocketServerEvent(type: "room_marked_unread_update", fields: [
            "room_ids": .array([.string("r2")]), "marked_unread": .bool(true), "read_all": .bool(false),
        ]))
        try await v4WaitUntil { list.chats.first { $0.roomID == "r2" }?.markedUnread == true }

        await socket.emit(WebSocketServerEvent(type: "room_marked_unread_update", fields: [
            "room_ids": .array([.string("r2")]), "marked_unread": .bool(false), "read_all": .bool(true),
        ]))
        try await v4WaitUntil { list.chats.allSatisfy { !$0.isUnreadForList } }
        await realtime.stop()
    }

    // MARK: 新建聊天目录

    func testNewChatDirectoryGroupsByDisplayNameAndSearches() {
        let contacts = [
            ContactSummary(userID: "1", username: "5215500000001", nickname: "Óscar"),
            ContactSummary(userID: "2", username: "5215500000002", nickname: "ana"),
            ContactSummary(userID: "3", username: "5215500000003", nickname: "Beto", remark: "Álvaro (proveedor)"),
            ContactSummary(userID: "4", username: "5215500000004", nickname: nil),
            ContactSummary(userID: "5", username: "zeta", nickname: "李雷"),
        ]
        let sections = V4NewChatDirectory.sections(contacts: contacts)
        XCTAssertEqual(sections.map(\.letter), ["A", "O", "#"], "按显示名（备注优先）首字母分组，去重音；非字母归 #，排最后")
        XCTAssertEqual(sections[0].contacts.map(\.userID), ["3", "2"], "组内按折叠后的名称排序")
        XCTAssertEqual(sections[1].contacts.map(\.userID), ["1"])
        XCTAssertEqual(Set(sections[2].contacts.map(\.userID)), ["4", "5"])

        func ids(_ query: String) -> [String] {
            V4NewChatDirectory.sections(contacts: contacts, query: query).flatMap(\.contacts).map(\.userID)
        }
        XCTAssertEqual(ids("oscar"), ["1"], "不区分重音与大小写")
        XCTAssertEqual(ids("PROVEEDOR"), ["3"], "匹配备注")
        XCTAssertEqual(ids("beto"), ["3"], "有备注时仍可按原昵称搜到")
        XCTAssertEqual(ids("0000004"), ["4"], "匹配账号")
        XCTAssertEqual(ids("  "), ids(""), "空白关键词等于不搜索")
        XCTAssertEqual(ids("").count, contacts.count)
        XCTAssertTrue(ids("nadie").isEmpty)
    }

    // MARK: 文案

    func testNewChatListStringsExistInEveryLanguageWithoutChineseOutsideZhHans() {
        let keys = [
            "v4_folder_all", "v4_folder_unread", "v4_folder_private", "v4_folder_groups",
            "v4_chats_edit", "v4_chats_done", "v4_chats_selected_count",
            "v4_chat_mark_unread", "v4_chat_mark_read", "v4_chat_read_all", "v4_chat_mute", "v4_chat_unmute",
            "v4_chat_unarchive", "v4_archive_title", "v4_archive_tip", "v4_archive_empty_title", "v4_archive_empty_text",
            "v4_archive_back", "v4_chats_empty_title", "v4_chats_empty_text", "v4_chats_empty_action",
            "v4_folder_empty_title", "v4_folder_empty_text",
            "v4_toast_pinned", "v4_toast_unpinned", "v4_toast_muted", "v4_toast_unmuted", "v4_toast_marked_read",
            "v4_toast_marked_unread", "v4_toast_read_count", "v4_toast_archived", "v4_toast_archived_count",
            "v4_toast_unarchived", "v4_toast_deleted", "v4_toast_deleted_count", "v4_delete_chats_title",
            "v4_new_chat_search", "v4_new_chat_empty_title", "v4_new_chat_empty_text",
            "v4_new_chat_no_match_title", "v4_new_chat_no_match_text",
            "v4_chat_unread_separator", "v4_chat_forwarded_from", "v4_chat_forwarded", "v4_chat_input_placeholder",
            "v4_chat_role_admin", "v4_chat_role_owner", "v4_chat_open_info", "v4_voice_play", "v4_voice_pause",
            "v4_poll_votes", "v4_poll_no_votes",
        ]
        for language in AppLanguage.allCases {
            guard let bundle = RedCodeL10n.bundle(for: language) else {
                XCTFail("\(language) 缺少资源")
                continue
            }
            for key in keys {
                let value = bundle.localizedString(forKey: key, value: "__missing__", table: "L10nV4")
                XCTAssertNotEqual(value, "__missing__", "\(language) 缺少 \(key)")
                // 日语本身使用汉字，不在“不得出现中文”的检查范围内。
                if !language.isChinese, language != .japanese {
                    XCTAssertFalse(RedCodeUserText.containsCJK(value), "\(language) 的 \(key) 含中文")
                }
            }
        }
        XCTAssertEqual(RedCodeL10n.format("v4_chats_selected_count", 3), "3 seleccionados")
        XCTAssertEqual(RedCodeL10n.format("v4_chat_forwarded_from", "Ana"), "Reenviado de Ana")
    }
}

// MARK: - 测试替身

actor V4StubAPI: ChatV4APIService {
    struct Marked: Equatable, Sendable {
        let roomID: String
        let marked: Bool
    }

    private var folderResponses: [Result<ChatFoldersPage, Error>] = []
    private(set) var folderSinces: [String?] = []
    private(set) var markedCalls: [Marked] = []
    private(set) var readAllCount = 0
    private var markedError: Error?
    private var readAllError: Error?

    func enqueueFolders(_ result: Result<ChatFoldersPage, Error>) { folderResponses.append(result) }
    func setMarkedError(_ error: Error?) { markedError = error }
    func setReadAllError(_ error: Error?) { readAllError = error }

    func fetchChatFolders(since: String?, token: String) async throws -> ChatFoldersPage {
        folderSinces.append(since)
        guard !folderResponses.isEmpty else { return ChatFoldersPage(folders: [], serverTime: "T0") }
        return try folderResponses.removeFirst().get()
    }

    func setMarkedUnread(roomID: String, marked: Bool, token: String) async throws {
        if let markedError { throw markedError }
        markedCalls.append(Marked(roomID: roomID, marked: marked))
    }

    func markAllRoomsRead(token: String) async throws -> ReadAllRoomsResult {
        readAllCount += 1
        if let readAllError { throw readAllError }
        return ReadAllRoomsResult(roomsRead: 1, markedUnreadCleared: 1)
    }
}

actor V4StubChatAPI: ChatAPIService {
    struct Read: Hashable, Sendable {
        let roomID: String
        let messageID: String
    }

    private let chats: [ChatSummary]
    private(set) var readCalls: [Read] = []
    private(set) var deleteCalls: [String] = []
    private var readError: Error?

    init(chats: [ChatSummary] = []) {
        self.chats = chats
    }

    func setReadError(_ error: Error?) { readError = error }

    func fetchChats(token: String) async throws -> [ChatSummary] { chats }

    func loadMessages(roomID: String, token: String, limit: Int, beforeID: String?, sinceID: String?) async throws -> [ChatMessage] { [] }

    func sendTextMessage(roomID: String, content: String, quotedMessageID: String?, token: String) async throws -> ChatMessage {
        ChatMessage(id: "sent", roomID: roomID, senderID: "me", senderName: "Yo", content: content, timestamp: Date())
    }

    func markMessagesAsRead(roomID: String, messageID: String, token: String) async throws {
        if let readError { throw readError }
        readCalls.append(Read(roomID: roomID, messageID: messageID))
    }

    func deleteChat(roomID: String, token: String) async throws { deleteCalls.append(roomID) }

    func deleteMessage(roomID: String, messageID: String, token: String) async throws -> ChatMessage {
        ChatMessage(id: messageID, roomID: roomID, senderID: "me", senderName: "Yo", content: "", timestamp: Date(), isDeleted: true)
    }

    func setMessagePinned(roomID: String, messageID: String, pinned: Bool, token: String) async throws {}

    func addMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }

    func removeMessageReaction(roomID: String, messageID: String, reactionKey: String, token: String) async throws -> [MessageReactionSummary] { [] }

    func fetchMessageReactions(roomID: String, messageID: String, token: String) async throws -> [MessageReactionSummary] { [] }
}

actor V4StubConversationAPI: ChatConversationAPIService {
    private let error: Error?
    private(set) var restored: [String] = []

    init(error: Error? = nil) {
        self.error = error
    }

    func restoreChat(roomID: String, token: String) async throws {
        if let error { throw error }
        restored.append(roomID)
    }

    func clearMessages(roomID: String, token: String) async throws -> ClearRoomMessagesResult {
        ClearRoomMessagesResult(roomID: roomID, deletedCount: 0)
    }
}

actor V4StubWebSocket: ChatWebSocketService {
    private let stream: AsyncStream<WebSocketServerEvent>
    private let continuation: AsyncStream<WebSocketServerEvent>.Continuation

    init() {
        var continuation: AsyncStream<WebSocketServerEvent>.Continuation!
        stream = AsyncStream { continuation = $0 }
        self.continuation = continuation
    }

    func connect(accessToken: String?) async throws {}
    func disconnect() async {}
    func ensureRoomsSubscribed(_ roomIDs: [String], pruneMissing: Bool) async {}
    func eventStream() async -> AsyncStream<WebSocketServerEvent> { stream }

    func snapshot() async -> WebSocketClientSnapshot {
        WebSocketClientSnapshot(
            status: .authenticated,
            connectionID: nil,
            lastError: "",
            desiredRooms: [],
            subscribedRooms: [],
            pendingRooms: [],
            reconnectAttempts: 0
        )
    }

    func emit(_ event: WebSocketServerEvent) {
        continuation.yield(event)
    }
}

@MainActor
func v4WaitUntil(timeout: TimeInterval = 2, _ predicate: @MainActor () async throws -> Bool) async throws {
    let deadline = Date().addingTimeInterval(timeout)
    while Date() < deadline {
        if try await predicate() { return }
        try await Task.sleep(nanoseconds: 20_000_000)
    }
    XCTFail("条件在超时前未满足")
}
