import SwiftUI
import AVKit
import PhotosUI
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage
import UniformTypeIdentifiers

#if canImport(UIKit)
import UIKit
#elseif canImport(AppKit)
import AppKit
#endif

/// 操作面板 / 翻译语言选择的弹出路由（按消息 ID 定位，弹出时聊天页仍在前台，可取最新消息）。
struct ChatMessageRoute: Identifiable, Hashable {
    let messageID: String
    var id: String { messageID }
}

/// 翻译语言选择弹层确认后暂存的选择；等弹层完全收起再发起翻译，避免首次使用说明 alert
/// 在 sheet 退出动画期间被系统丢弃（表现为点了翻译没有反应，之后自动翻译也因未确认而一直不工作）。
private struct PendingTranslationPick: Equatable {
    let messageID: String
    let source: TranslationLanguage
    let target: TranslationLanguage
}

/// 转发页路由：单条（菜单 / 预览）或多选的多条（按时间顺序）。
///
/// 推入时就快照目标页需要的字段（消息 ID 与首条预览文字），目的地不再回查聊天页消息列表：
/// 子页推入后聊天页 `onDisappear` 会 `leaveRoom()` 清空消息，聊天页重算 body 时目的地闭包随之重算，
/// 回查不到消息就退化成 `EmptyView`，推入的页面只剩系统返回键（v3 2.5.0 同类修复，见 `ChatMessagePushRoute`）。
struct ChatForwardRoute: Identifiable, Hashable {
    let messageIDs: [String]
    let previewText: String
    var id: String { messageIDs.joined(separator: ",") }

    init(messageIDs: [String], previewText: String) {
        self.messageIDs = messageIDs
        self.previewText = previewText
    }

    /// 按传入顺序快照；空数组时预览为空。
    init(messages: [ChatMessage]) {
        self.init(messageIDs: messages.map(\.id), previewText: messages.first?.translatableText ?? "")
    }
}

/// 已读详情页的推入路由：推入时就快照目标页需要的消息（v4 已读页要渲染该消息的预览气泡）。
///
/// 不能在目的地闭包里再按 ID 回查 `controller.message(withID:)`：子页推入后聊天页 `onDisappear`
/// 会 `leaveRoom()` 清空消息，聊天页重算 body 时目的地闭包随之重算，回查不到消息就退化成 `EmptyView`，
/// 推入的页面只剩系统返回键（iOS 27 上稳定复现；iOS 15 的 NavigationLink 回退路径同理）。
/// 相等与哈希只看 ID / 发送者 / 预览文字，消息快照本身不参与（避免导航状态因消息内容变化而抖动）。
struct ChatMessagePushRoute: Identifiable, Hashable {
    let messageID: String
    let senderID: String
    let previewText: String
    /// 推入时的消息快照；只用字段构造（测试）时为 nil。
    let message: ChatMessage?
    var id: String { messageID }

    init(messageID: String, senderID: String, previewText: String) {
        self.messageID = messageID
        self.senderID = senderID
        self.previewText = previewText
        self.message = nil
    }

    init(message: ChatMessage) {
        self.messageID = message.id
        self.senderID = message.senderID
        self.previewText = message.translatableText
        self.message = message
    }

    static func == (lhs: ChatMessagePushRoute, rhs: ChatMessagePushRoute) -> Bool {
        lhs.messageID == rhs.messageID && lhs.senderID == rhs.senderID && lhs.previewText == rhs.previewText
    }

    func hash(into hasher: inout Hasher) {
        hasher.combine(messageID)
        hasher.combine(senderID)
        hasher.combine(previewText)
    }
}

/// 从聊天页推入群公告页（v4 `V4GroupAnnouncementView`）：控制器由 `@StateObject` 持有，
/// 聊天页重算 body 时不重建（否则公告页状态会丢）。
struct GroupAnnouncementDestination: View {
    @StateObject private var controller: GroupManagementController
    let authController: AuthController
    let chatListController: ChatListController
    let contactsController: ContactsController
    let chat: ChatSummary
    let directContact: GroupDirectContactActions?

    init(
        makeController: @escaping @MainActor () -> GroupManagementController,
        authController: AuthController,
        chatListController: ChatListController,
        contactsController: ContactsController,
        chat: ChatSummary,
        directContact: GroupDirectContactActions?
    ) {
        _controller = StateObject(wrappedValue: makeController())
        self.authController = authController
        self.chatListController = chatListController
        self.contactsController = contactsController
        self.chat = chat
        self.directContact = directContact
    }

    var body: some View {
        V4GroupAnnouncementView(
            host: V4GroupHost(
                controller: controller, authController: authController, chatListController: chatListController,
                contactsController: contactsController, chat: chat, directContact: directContact
            )
        )
    }
}

struct ChatDetailView: View {
    @Environment(\.dismiss) var dismiss
    /// 021：iPad 分栏右栏的根聊天页（与本会话相同）不显示“返回列表”，删除后关闭右栏。
    @Environment(\.v4SplitRootChatID) var splitRootChatID
    @Environment(\.v4ChatPresenter) var chatPresenter
    @ObservedObject var authController: AuthController
    let chat: ChatSummary
    let realtimeController: ChatRealtimeController
    @ObservedObject var chatListController: ChatListController
    let makeGroupManagementController: (@MainActor () -> GroupManagementController)?
    @ObservedObject var contactsController: ContactsController
    let mediaAPI: (any MediaAPIService)?
    let emojiAPI: (any EmojiAPIService)?
    let attachmentCache: AttachmentFileCache?
    let chatPreferencesStore: (any ChatPreferencesStore)?
    let makeMessageSearchController: (@MainActor () -> MessageSearchController)?
    let makeEmojiStickerController: (@MainActor () -> EmojiStickerController)?
    let avatarCache: AvatarFileCache?
    let chatServices: ChatServices?
    let focusMessageID: String?
    /// 新建聊天详情控制器：群内「发消息」推入私聊时使用；为 nil 时不提供群内直接联系。
    let makeDetailController: (@MainActor () -> ChatDetailController)?
    /// 由上层直接清空路由返回（避免 iOS 17+ `navigationDestination(item:)` 与 `dismiss()` 竞态）；nil 时回退 `dismiss()`。
    let onBack: (() -> Void)?

    @StateObject var controller: ChatDetailController
    @StateObject var translation: MessageTranslationController
    /// 发送前翻译（`msg.send_translation`）：开关、翻译中、失败原因、首次使用说明。
    @StateObject var sendTranslation: SendTranslationController
    @Environment(\.redCodeMessagingGaps) var gaps
    /// 账号权益与账号设置的最新快照（来自环境里的控制器，`.onReceive` 同步）；订阅套餐的翻译能力据此开关。
    @State var entitlementsSnapshot: AccountEntitlements = .none
    @State var accountSettingsSnapshot: UserSettings?
    @StateObject var messageActions: MessageActionsController
    @StateObject var conversation: ChatConversationController
    @State var draftText = ""
    /// “翻译到输入框”后暂存的原文（仅内存）；发送时输入框仍是译文的小改才作为 `original_text` 带上。
    @State var translationStash: TranslationDraftStash?
    /// 恢复草稿写入输入框的文本：不是用户在输入，不上报“正在输入”（D14）。
    @State var typingSuppressedText: String?
    /// 空会话问候已发出（首条消息出现前禁用问候表情，防连点多发）。
    @State var isGreetingSent = false
    @State var showEmojiPalette = false
    /// 附件面板（v4 底部面板，原型 `attachSheet`）是否打开。
    @State var showMorePanel = false
    @State var emojiPanelTab: V4EmojiPanelTab = .emoji
    @State var attachTab: V4AttachTab = .photos
    @State var isStickerStorePresented = false
    @StateObject var emojiRecents = V4EmojiRecents()
    /// 输入框链接预览（011 FR-022/023）。
    @StateObject var linkPreviewDraft: V4LinkPreviewDraftController
    @ObservedObject var chatPreferences = V4ChatPreferences.shared
    @State var linkPreviewImages: V4LinkPreviewImageStore
    @State var backgroundPreference: ChatBackgroundPreference = .default
    @State var stickerController: EmojiStickerController? = nil
    @State var isPhotoPickerPresented = false
    /// T048：附件“拍照或录像”的系统相机与相机权限引导。
    @State var isCameraPresented = false
    @State var isCameraGuidePresented = false
    @State var pendingFiles: [PreparedUploadFile] = []
    @State var isPreparingMedia = false
    /// 带附件发送时服务端策略预检中（与“处理中”分开：预检期间仍可能拖入 / 粘贴附件，互不复位）。
    @State var isPreflightingSend = false
    /// 图片默认压缩发送；打开后改发原图（不压缩，仍走 image 通道）。
    @State var sendOriginalImages = false
    @State var imageVariants = ImageSendVariants()
    @State var isFileImporterPresented = false
    /// 长按菜单浮层当前对应的消息。
    @State var actionSheetMessageID: String?
    /// 021 FR-021：消息右键（按位置分发，见 `V4SecondaryClickRegistry`）。
    @State var secondaryClicks = V4SecondaryClickRegistry()
    /// 021 FR-030：有内容正拖到聊天区上方。
    @State var isDropTargeted = false
    /// 所在 Tab 是否可见（外壳切 Tab 只改透明度，隐藏 Tab 里的聊天页仍在窗口上）。
    @Environment(\.presenceTabSelected) var isTabSelected
    /// 菜单里“N 人已读”的头像堆叠（打开菜单时按需拉取）；nil 表示尚未取到。
    @State var menuReadStack: V4ReadStackModel?
    @State var translatePickerMessageID: String?
    @State private var pendingTranslationPick: PendingTranslationPick?
    enum DetailRoute: Identifiable, Hashable {
        case forward(ChatForwardRoute)
        case reads(ChatMessagePushRoute)
        case groupAnnouncement
        case inviteJoin(V4InviteJoinRoute)

        var id: String {
            switch self {
            case .forward(let route): "forward:\(route.id)"
            case .reads(let route): "reads:\(route.id)"
            case .groupAnnouncement: "groupAnnouncement"
            case .inviteJoin(let route): "inviteJoin:\(route.id)"
            }
        }
    }

    @State var route: DetailRoute?
    /// 多选模式（nil = 未进入）。
    @State var selection: V4MessageSelection?
    @State var confirmDeleteSelection = false
    /// 置顶条轮换位置。
    @State var pinCarousel = V4PinnedCarousel()
    /// 会话内搜索模式（nil = 未进入）与其搜索控制器。
    @State var searchState: V4ChatSearchState?
    @State var searchController: MessageSearchController?
    @State var searchTask: Task<Void, Never>?
    @State var highlightedMessageID: String?
    /// 2 条以上置顶时点置顶栏弹出的列表。
    @State var isPinnedListPresented = false
    @State var toastMessage: String?
    /// 群主/管理员撤回他人消息的二次确认。
    @State var recallConfirmMessageID: String?
    /// 019：待确认删除（仅自己）的消息；私聊全部为自己消息时可勾“同时为对方删除”（= 撤回）。
    @State var pendingDeletion: [ChatMessage] = []
    @State var isDeleteConfirmPresented = false
    @State var deleteForPeer = false
    /// 019：多选撤回的二次确认。
    @State var pendingRecall: [ChatMessage] = []
    /// 群聊的权限判定（角色 + 群设置 member_can_pin_messages）；私聊/收藏夹不需要。
    @State var groupPolicy: GroupPolicy?
    /// 群成员（随 refreshPinPolicy 一起加载），用于按发送者查群内角色。
    @State var groupMembers: [RoomMember] = []
    /// 群事件触发的权限重读（合并 0.4 秒内的多条事件，011 T045）。
    @State var groupRefresh = GroupEventRefreshCoalescer()
    /// `refreshPinPolicy` 的代次号：旧请求晚返回时不覆盖新结果。
    @State var groupPolicyLoadGeneration = 0
    /// 群内直接联系：当前弹出的资料卡对象。
    @State var contactTarget: GroupContactTarget?
    /// D13 @成员候选：当前选中行（键盘上下键 / 回车），文本变化时回到首行。
    @State var mentionSelection = 0
    /// D13：用户按 Esc / 点空白关闭候选时的输入框文本；文本再变化（继续输入）后候选重新出现。
    @State var mentionDismissedText: String?
    /// D13：群成员索引（成员列表变化时重建一次，输入时只做字符串比较）与当前候选（输入变化时更新，不在 body 里现算）。
    @State var mentionRoster = GroupMention.Roster.empty
    @State var mentionSuggestions: GroupMention.Suggestions?
    /// D13：外接键盘上下键监听（仅候选显示期间挂载）。
    @State var mentionKeyboard = MentionKeyboardObserver()
    /// 未读分隔线画在哪条消息之前：进入会话、首屏消息加载完后算一次，之后不再移动。
    @State var unreadAnchorID: String?
    /// 首屏预定位进行中（约 0.2s）：列表先不显示，避免看到它从最新一条跳到落点的过程。
    @State var isPrePositioning = false
    /// 列表已经带着消息画出过一帧：之后的预定位不再隐藏列表（内容已在屏上，隐藏反而闪一下）。
    @State var hasPaintedMessages = false
    @State var didResolveUnreadAnchor = false
    /// 首屏异步跳转（如跳往最早未读 @）尚未完成，期间暂不启动 0.8s 视口已读落定计时。
    @State var isLandingPending = false
    /// 024：“@”快捷按钮上次跳到的未读 @ 消息（逐条往后走用）。
    @State var lastMentionJumpID: String?
    /// “回到底部”：是否在底部、离开底部后的新消息数（011 T046，见 `V4ScrollToLatest`）。
    @State var scrollToLatest = V4ScrollToLatest()
    /// 离开底部超过 0.25 秒才显示按钮（新消息追加、自动滚动时哨兵行短暂移出不闪按钮）。
    @State var showsLatestButton = false
    /// 底部哨兵行此刻是否在屏上（onAppear / onDisappear 原样记录，不经“在底部”状态机过滤）。
    @State var isBottomSentinelOnScreen = false
    /// 顶部哨兵行是否在屏幕上；上拉加载更早历史时用，加载中不重复触发（017）。
    @State var isTopSentinelOnScreen = false
    @State var isLoadingOlderHistory = false
    /// 首屏窗口的截止时间：列表出现时设定，窗口内滚到底部不带动画（见 `scrollToBottom`）。
    @State var initialScrollDeadline: Date?
    /// 已完成首次进房（加载 + 首屏定位）。从用户详情等子页返回时页面还在导航栈里，不重新进房、不重新滚动。
    @State var hasEnteredRoom = false
    @State var olderHistoryTask: Task<Void, Never>?
    @State var latestButtonTask: Task<Void, Never>?
    /// 视口已读（015 FR-021/022）：只在前台、会话页可见且首屏定位完成后按视口内的他人消息上报。
    @State var readReporter = ChatViewportReadReporter()
    /// 倒排列表的位置保持与真实可见行（见 `V4InvertedListPin`）。
    @State var listPin = V4InvertedListPin()
    /// 本次进入会话后已完成 enterRoom（已读水位已就绪）。
    @State var isReadWatermarkReady = false
    /// 已排定“首屏定位完成”（每次进入会话一次）。
    @State var isReadSettleScheduled = false
    /// “回到底部”本次离开底部后已跳过一次第一条未读（015 FR-023：有未读时第一次点击跳第一条未读，再点回到底部）。
    @State var didJumpToFirstUnread = false
    @Environment(\.v4Theme) var theme
    /// 离屏快照里输入框改画静态文字。
    @Environment(\.v4StaticRendering) var staticRendering
    /// 按住录音（批次 C 组件）：手势层 + 状态机 + 录音器；转文字走 Apple 设备端离线识别。
    @StateObject var voiceHold = VoiceHoldRecorder(recorder: VoiceRecorderController())
    @StateObject var voiceTranscription = VoiceTranscriptionController(transcriber: AppleOnDeviceVoiceTranscriber())
    /// 输入区处于“按住录音”模式（对照 Android：麦克风 ↔ 键盘切换）。
    @State var isVoiceMode = false
    let attachmentDrafts = PendingAttachmentDraftStore()
    @Environment(\.scenePhase) var scenePhase
    /// 会话草稿（011 T052）：打开时恢复、输入变化时写入、发送清空后清除。
    @Environment(\.chatDraftStore) var draftStore

    init(
        authController: AuthController,
        chat: ChatSummary,
        realtimeController: ChatRealtimeController,
        controller: ChatDetailController,
        chatListController: ChatListController,
        makeGroupManagementController: (@MainActor () -> GroupManagementController)? = nil,
        contactsController: ContactsController,
        mediaAPI: (any MediaAPIService)? = nil,
        emojiAPI: (any EmojiAPIService)? = nil,
        attachmentCache: AttachmentFileCache? = nil,
        chatPreferencesStore: (any ChatPreferencesStore)? = nil,
        makeMessageSearchController: (@MainActor () -> MessageSearchController)? = nil,
        makeEmojiStickerController: (@MainActor () -> EmojiStickerController)? = nil,
        avatarCache: AvatarFileCache? = nil,
        chatServices: ChatServices? = nil,
        focusMessageID: String? = nil,
        makeDetailController: (@MainActor () -> ChatDetailController)? = nil,
        onBack: (() -> Void)? = nil
    ) {
        _authController = ObservedObject(wrappedValue: authController)
        self.chat = chat
        self.realtimeController = realtimeController
        _chatListController = ObservedObject(wrappedValue: chatListController)
        self.makeGroupManagementController = makeGroupManagementController
        _contactsController = ObservedObject(wrappedValue: contactsController)
        self.mediaAPI = mediaAPI
        self.emojiAPI = emojiAPI
        self.attachmentCache = attachmentCache
        self.chatPreferencesStore = chatPreferencesStore
        self.makeMessageSearchController = makeMessageSearchController
        self.makeEmojiStickerController = makeEmojiStickerController
        self.avatarCache = avatarCache
        self.chatServices = chatServices
        self.focusMessageID = focusMessageID
        self.makeDetailController = makeDetailController
        self.onBack = onBack
        controller.primeFromCache(roomID: chat.roomID)
        _controller = StateObject(wrappedValue: controller)
        // 端到端加密会话不把网址发给服务端解析（预览只在明文模式生效）。
        let linkPreviewE2EE = chatServices?.isEndToEndEncrypted
        _linkPreviewDraft = StateObject(wrappedValue: V4LinkPreviewDraftController(
            api: chatServices?.linkPreview,
            isEnabled: {
                V4ChatPreferences.shared.linkPreviewDisplay && V4ChatPreferences.shared.sendsLinkPreviews
                    && !(linkPreviewE2EE?() ?? false)
            }
        ))
        _linkPreviewImages = State(initialValue: chatServices?.linkPreviewImageStore ?? V4LinkPreviewImageStore(api: chatServices?.linkPreview))
        controller.onMessageSent = { [weak chatListController, weak authController] sent in
            try? chatListController?.applyIncomingMessage(sent, currentUserID: authController?.session?.user.id)
        }
        let isE2EE: @MainActor () -> Bool
        if let chatServices {
            isE2EE = chatServices.isEndToEndEncrypted
        } else {
            isE2EE = { false }
        }
        _translation = StateObject(wrappedValue: MessageTranslationController(
            api: chatServices?.translation,
            consent: chatServices?.translationConsent,
            isEndToEndEncrypted: isE2EE
        ))
        _sendTranslation = StateObject(wrappedValue: SendTranslationController(
            api: chatServices?.translation,
            consent: chatServices?.translationConsent,
            isEndToEndEncrypted: isE2EE
        ))
        _messageActions = StateObject(wrappedValue: MessageActionsController(
            api: chatServices?.actions ?? UnavailableChatActionsAPI(),
            isEndToEndEncrypted: isE2EE,
            onEdited: { edited in
                _ = try? controller.applyEditedMessage(edited)
                try? chatListController.applyMessageEdited(roomID: edited.roomID, messageID: edited.id, content: edited.content)
            }
        ))
        _conversation = StateObject(wrappedValue: ChatConversationController(
            roomID: chat.roomID,
            roomType: chat.roomType,
            currentUserID: authController.session?.user.id ?? "",
            api: chatServices?.conversation,
            loadRuntime: { [weak controller] in await controller?.loadMessageRuntime() },
            // 群聊仅群主可清空：需要房间 owner_id（此前未注入，群设置里的“清空聊天记录”永远不显示）。
            loadOwnerID: { [weak authController] in
                guard chat.roomType == .group,
                      let rooms = chatServices?.rooms,
                      let token = await authController?.session?.token else { return nil }
                return try? await rooms.getRoom(roomID: chat.roomID, token: token).ownerID
            },
            onHistoryCleared: { [weak controller, weak chatListController] in
                try controller?.applyHistoryCleared(roomID: chat.roomID)
                try chatListController?.applyHistoryCleared(roomID: chat.roomID)
            }
        ))
    }

    var avatarContext: ChatAvatarContext {
        ChatAvatarContext(token: authController.session?.token, mediaAPI: mediaAPI, avatarCache: avatarCache)
    }

    var currentUserID: String { authController.session?.user.id ?? "" }

    /// 聊天背景：默认 v4 壁纸（渐变 + 纹样）；用户在聊天设置里选了预设背景色时用纯色（沿用现有偏好）。
    @ViewBuilder
    var chatBackground: some View {
        if let option = V4ChatWallpaperOption.from(backgroundPreference) {
            V4ChatWallpaper(option: option)
        } else if backgroundPreference.kind == .preset {
            backgroundPreference.swiftUIColor
        } else {
            V4ChatWallpaper()
        }
    }

    /// 会话列表里这个会话的最新状态（静音等）；不在列表里时用进入时的快照。
    var liveChat: ChatSummary {
        chatListController.chats.first { $0.roomID == chat.roomID } ?? chat
    }

    /// 返回键上的数字：其它有未读（含手动标未读）的会话数（原型 `gBack("chats", n)`）。
    var otherUnreadChatCount: Int {
        chatListController.chats.reduce(0) { $0 + ($1.roomID != chat.roomID && $1.isUnreadForList ? 1 : 0) }
    }

    var chatTitle: String {
        chat.roomType == .favorite
            ? RedCodeL10n.string("chat_favorite_chat")
            : PeerAccountPresentation.conversationTitle(for: liveChat, remarks: contactsController.friendRemarks)
    }

    /// 修饰符链分四段并用 `AnyView` 截断类型嵌套。整条链写在一个 `body` 里时，其泛型类型嵌套数十层，
    /// Release 包在真机上从“联系人资料页 → 发消息”推入本页时，Swift 运行时递归解析该类型名会耗尽主线程 1 MB 栈而闪退
    /// （`swift_getTypeByMangledName` 栈溢出；模拟器与 Debug 不复现）。新增修饰符时加到对应分段，不要合并回一条链。
    var body: some View {
        bodyNavigation
    }

    private var bodyContent: AnyView {
        AnyView(bodyContentChain)
    }

    private var bodyContentChain: some View {
        VStack(spacing: 0) {
            topArea
            if searchState == nil, selection == nil {
                chatNoticeBar
            }
            if searchState == nil {
                pinnedBar
            }
            messageList
                .environment(\.v4MessageTapGuard, { [listPin] in listPin.shouldSuppressTap() })
                .environment(\.v4SearchHighlight, activeSearchHighlight)
                .environment(\.v4InviteLinkOpener, inviteLinkOpener)
                .environment(\.v4LinkPreviewServices, V4LinkPreviewServices(
                    token: authController.session?.token,
                    imageStore: linkPreviewImages,
                    displayEnabled: chatPreferences.linkPreviewDisplay
                ))
                .mediaPreviewActions(mediaPreviewActions)
                .overlay {
                    if let state = searchState, state.status == .none {
                        V4ChatSearchNoneCard().allowsHitTesting(false)
                    }
                }
            bottomArea
        }
        .background(chatBackground.ignoresSafeArea())
        .overlay {
            if let id = actionSheetMessageID, let message = menuMessage(withID: id) {
                messageMenu(for: message)
                    .transition(.opacity.animation(V4Motion.eased(0.18)))
            }
        }
        .v4EscapeCloses(actionSheetMessageID != nil) { closeMenu() }
        .v4EscapeCloses(mentionSuggestions != nil && actionSheetMessageID == nil) { dismissMentionSuggestions() }
        // 021 FR-021：聊天页在窗口上时，右键消息弹出与长按相同的菜单（菜单已打开时不响应）。
        .v4SecondaryClickHost(secondaryClicks, isActive: actionSheetMessageID == nil && isTabSelected)
        #if canImport(UIKit)
        // 021 FR-030：拖入图片 / 视频 / 文件进待发送区（与相册、文件选取同一条路），输入栏可用时才接收。
        .onDrop(of: [.item], isTargeted: $isDropTargeted) { providers in
            guard canAcceptDrop else { return false }
            Task { await handleDroppedProviders(providers) }
            return true
        }
        .overlay {
            if isDropTargeted, canAcceptDrop {
                V4DropHint().transition(.opacity)
            }
        }
        #if DEBUG
        // 021 T031：XCUITest 无法跨 App 拖放，这里在 DEBUG 下用启动环境变量合成一个文件 provider，
        // 走与真实拖放同一个 `handleDroppedProviders`（不覆盖 `onDrop` 手势本身）。
        .task {
            guard ProcessInfo.processInfo.environment["RED_CODE_UI_TESTING_DROP_FILE"] == "1" else { return }
            let dir = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)
            try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            let url = dir.appendingPathComponent("drop-test.pdf")
            try? Data("%PDF-1.4\n%%EOF\n".utf8).write(to: url)
            // 与“文件”App 拖出的条目相近：只登记 PDF 文件表示，名字走 suggestedName。
            let provider = NSItemProvider()
            provider.suggestedName = "drop-test.pdf"
            provider.registerFileRepresentation(forTypeIdentifier: "com.adobe.pdf", fileOptions: [], visibility: .all) { completion in
                completion(url, false, nil)
                return nil
            }
            guard canAcceptDrop else { return }
            await handleDroppedProviders([provider])
        }
        #endif
        #endif
    }

    private var bodyOverlays: AnyView {
        AnyView(bodyOverlaysChain)
    }

    private var bodyOverlaysChain: some View {
        bodyContent
        // 021 FR-003：气泡宽度按聊天区实际宽度（iPad 分栏 / 小窗口），不按屏幕宽度；
        // 放在长按菜单浮层之后，菜单里的预览气泡与列表气泡同宽。
        .v4MeasuresChatContentWidth()
        .redCodeHidesBottomNavigation()
        .redcodeHidesNavigationBar()
        .presenceChatTracking(peerID: chat.roomType == .privateChat ? chat.friendUserID : nil)
        .overlay {
            if (controller.isLoading && controller.messages.isEmpty) || isPrePositioning {
                // 与日期胶囊同一套样式（半透明深色胶囊 + 白字），不用整块玻璃卡片：卡片盖在聊天壁纸上太突兀。
                HStack(spacing: 8) {
                    V4Spinner(size: 14, color: .white)
                    Text(verbatim: RedCodeL10n.string("chat_loading"))
                        .font(theme.font(.sm, weight: .medium))
                        .foregroundColor(.white)
                }
                .padding(.vertical, 7)
                .padding(.horizontal, 14)
                .background(Capsule().fill(theme.colors.systemPill))
                .accessibilityElement(children: .combine)
            }
        }
        .overlay(alignment: .bottom) {
            if let message = controller.errorMessage {
                V4ChatErrorBanner(message: message) {
                    controller.setErrorMessage(nil)
                }
                .padding(.horizontal, 12)
                .padding(.bottom, 72)
            }
        }
        .overlay {
            if showMorePanel {
                attachSheet.transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .overlay {
            V4VoiceRecordingOverlay(recorder: voiceHold, transcribeAvailable: voiceTranscription.availability.isUsable)
        }
        .voiceRecordingNotices(voiceHold)
        .v4Toast($toastMessage)
        .v4Sheet(isPresented: $isDeleteConfirmPresented) { deleteConfirmPanel }
        .alert(
            RedCodeL10n.format("v4_recall_confirm_title_count", pendingRecall.count),
            isPresented: Binding(get: { !pendingRecall.isEmpty }, set: { if !$0 { pendingRecall = [] } })
        ) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) { pendingRecall = [] }
            Button(RedCodeL10n.string("v4_chat_menu_recall"), role: .destructive) {
                let targets = pendingRecall
                pendingRecall = []
                performRecall(targets)
            }
        } message: {
            Text(RedCodeL10n.string("v4_recall_confirm_text"))
        }
        .onChange(of: controller.jumpNotice) { notice in
            guard let notice else { return }
            toastMessage = notice
            controller.clearJumpNotice()
        }
        .sheet(isPresented: $isPinnedListPresented) {
            V4PinnedListSheet(
                messages: controller.pinnedMessages,
                canUnpin: canPinMessages,
                onSelect: { selectPinned($0) },
                onUnpin: { pin($0, pinned: false) },
                onUnpinAll: { unpinAll() },
                onClose: { isPinnedListPresented = false }
            ) { message in
                previewBubble(message)
            }
            .v4Theme(theme)
            .chatSheetDetentsFitContent()
        }
        .onChange(of: controller.pinnedMessages.isEmpty) { isEmpty in
            // 列表里最后一条被取消置顶（或被删除）后自动收起。
            if isEmpty { isPinnedListPresented = false }
        }
        .onChange(of: controller.pinnedMessages.map(\.id)) { _ in
            // 置顶变化后回到最新一条。
            pinCarousel.reset()
        }
        .onChange(of: controller.displayedMessages.map(\.id)) { _ in
            // 被撤回 / 删除的消息移出多选。
            selection?.prune(keeping: controller.displayedMessages)
        }
        .alert(
            RedCodeL10n.format("v4_chat_delete_selected_title", selection?.count ?? 0),
            isPresented: $confirmDeleteSelection
        ) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) {}
            Button(RedCodeL10n.string("chat_delete"), role: .destructive) { deleteSelection() }
        } message: {
            Text(RedCodeL10n.string("v4_chat_delete_selected_body"))
        }
    }

    /// 页面被弹出 / 移出层级：停止已读上报、断开实时、清空会话状态。（用户详情等子页盖住时不走这里。）
    /// 注意：不要在这里写任何 `@State`。它可能在 SwiftUI 销毁整页视图（`dismantleUIViewController`）时被调用，
    /// 此时改 State 会触发独占访问检查 abort（真机 iOS 15.4 崩溃日志）；页面重新进入会得到全新的 State，也无需复位。
    func leaveRoomForGood() {
        hideKeyboard()
        readReporter.reset()
        groupRefresh.cancel()
        realtimeController.detachDetailController(controller)
        olderHistoryTask?.cancel()
        controller.leaveRoom()
        // 这些回调的闭包捕获了整个视图值，而它们挂在视图自己的 StateObject / 观察者上，不清掉会形成引用环，
        // 页面退出后整页对象图（控制器、翻译、消息操作等）释放不了。
        voiceHold.onRecorded = nil
        voiceHold.onTranscribeRequested = nil
        voiceHold.canTranscribe = { false }
        mentionKeyboard.stop()
    }

    private var bodyLifecycle: AnyView {
        AnyView(bodyLifecycleChain)
    }

    private var bodyLifecycleChain: some View {
        bodyOverlays
        .onAppear {
            AppLog.info("nav", "chat appear room=\(LogFormat.id(chat.roomID)) entered=\(hasEnteredRoom)")
            controller.primeFromCache(roomID: chat.roomID)
        }
        .v4OnPop {
            AppLog.info("nav", "chat popped room=\(LogFormat.id(chat.roomID))")
            leaveRoomForGood()
        }
        .task {
            if hasEnteredRoom {
                // 从子页返回：消息与滚动位置都还在，只恢复已读可见性。
                syncReadPageVisibility()
                return
            }
            realtimeController.connectionIndicator.activate()
            // 聊天背景偏好读本机设置，放在进房（网络）之前，避免先画默认壁纸再换。
            await loadBackgroundPreference()
            restoreTextDraft()
            restoreAttachmentDraft()
            configureVoice()
            configureViewportRead()
            let readSession = readReporter.session
            let enterStart = Date()
            await enterRoom()
            AppLog.info(
                "nav",
                "chat entered room=\(LogFormat.id(chat.roomID)) ms=\(Int(Date().timeIntervalSince(enterStart) * 1000)) "
                    + "cancelled=\(Task.isCancelled) messages=\(controller.displayedMessages.count) loading=\(controller.isLoading)"
            )
            readWatermarkReady(session: readSession)
            if !Task.isCancelled { hasEnteredRoom = true }
            #if DEBUG
            await applyUITestAttachments()
            #endif
            await loadMenuState()
            focusIfNeeded()
        }
        .onReceive(realtimeController.groupRoomChanges) { change in
            guard chat.roomType == .group, change.roomID == chat.roomID else { return }
            scheduleGroupPolicyRefresh(ownership: change.affectsOwnership)
        }
        .onReceive(realtimeController.ownReadProgress) { progress in
            guard progress.roomID == chat.roomID else { return }
            readReporter.acknowledge(progress.watermark)
        }
        .onChange(of: isReadPageVisible) { _ in
            // Tab 切换、sheet / fullScreenCover 弹出收起（独立复核 #3）。
            syncReadPageVisibility()
            clearMarkedUnreadIfNeeded()
        }
        .onDisappear {
            // 被子页盖住或被弹出都会走到这里：只做不破坏页面状态的收尾；真正离开见 `leaveRoomForGood`。
            hideKeyboard()
            readReporter.setPageVisible(false)
            draftStore?.flush()
            realtimeController.typingOutput.stop(roomID: chat.roomID)
            voiceHold.cancel()
            voiceTranscription.cancel()
        }
        .onChange(of: scenePhase) { phase in
            // 切后台：安全取消正在进行的录音（C 状态机保证不残留录音文件）。
            if phase != .active {
                voiceHold.cancel()
                realtimeController.typingOutput.stop(roomID: chat.roomID)
            }
            // 015 FR-022：后台 / 非活跃不标已读；回到前台按当时的视口补报。
            readReporter.setAppActive(phase == .active)
            if phase == .active { clearMarkedUnreadIfNeeded() }
        }
        .onChange(of: pendingFiles.map(\.localURL)) { _ in
            persistAttachmentDraft()
        }
        .onChange(of: draftText) { text in
            persistTextDraft(text)
            typingDraftChanged(text)
        }
        .alert(
            RedCodeL10n.string("chat_recall_confirm_title"),
            isPresented: Binding(
                get: { recallConfirmMessageID != nil },
                set: { if !$0 { recallConfirmMessageID = nil } }
            )
        ) {
            Button(RedCodeL10n.string("chat_cancel"), role: .cancel) { recallConfirmMessageID = nil }
            Button(RedCodeL10n.string("chat_recall_message"), role: .destructive) {
                if let id = recallConfirmMessageID,
                   let message = controller.message(withID: id) {
                    recallSingle(message)
                }
                recallConfirmMessageID = nil
            }
        } message: {
            Text(RedCodeL10n.string("chat_recall_confirm_body"))
        }
    }

    private var bodyNavigation: some View {
        bodyLifecycle
        .sheet(item: translatePickerBinding, onDismiss: {
            guard let pick = pendingTranslationPick else { return }
            pendingTranslationPick = nil
            guard let message = controller.message(withID: pick.messageID) else { return }
            requestTranslation(message, source: pick.source, target: pick.target)
        }) { route in
            if let message = controller.message(withID: route.messageID) {
                TranslationPairSheet(
                    message: message,
                    uiLanguageTag: RedCodeL10n.effectiveLanguage.languageTag,
                    entitlements: entitlementsSnapshot,
                    onConfirm: { source, target in
                        pendingTranslationPick = PendingTranslationPick(
                            messageID: message.id, source: source, target: target
                        )
                        translatePickerMessageID = nil
                    },
                    onCancel: { translatePickerMessageID = nil }
                )
                .v4Theme(theme)
                .chatSheetDetentsFitContent()
            }
        }
        .modifier(ChatTranslationWiring(
            gaps: gaps,
            entitlements: $entitlementsSnapshot,
            accountSettings: $accountSettingsSnapshot,
            trigger: autoTranslateTrigger,
            run: runAutoTranslate
        ))
        .translationDisclosureAlert(
            isPresented: Binding(
                get: { translation.pendingDisclosure != nil },
                set: { if !$0 { translation.dismissDisclosure() } }
            ),
            onConfirm: {
                guard let token = authController.session?.token else { return }
                translation.confirmDisclosureNow(token: token)
            },
            onDismiss: { translation.dismissDisclosure() }
        )
        // 转发、已读详情、群公告、邀请加群彼此互斥，合并为单一枚举路由以规避 iOS 15 多兄弟隐藏 NavigationLink 冲突。
        .redcodeNavigationDestination(item: $route) { target in
            switch target {
            case .forward(let forwardRoute):
                forwardDestination(for: forwardRoute)
            case .reads(let readsRoute):
                readsDestination(for: readsRoute)
            case .groupAnnouncement:
                if let makeGroupManagementController {
                    GroupAnnouncementDestination(
                        makeController: makeGroupManagementController,
                        authController: authController,
                        chatListController: chatListController,
                        contactsController: contactsController,
                        chat: chat,
                        directContact: directContactActions
                    )
                    .v4Theme(theme)
                }
            case .inviteJoin(let inviteJoinRoute):
                inviteJoinDestination(inviteJoinRoute)
            }
        }
        .groupDirectContact(target: $contactTarget, actions: directContactActions)
    }

    /// 顶栏下方的置顶栏：只有存在置顶消息时出现。
    @ViewBuilder
    private var pinnedBar: some View {
        let pinned = controller.pinnedMessages
        if let current = pinCarousel.current(in: pinned) {
            V4PinnedBar(
                title: pinCarousel.title(count: pinned.count),
                preview: ChatPinnedPresentation.previewLine(current),
                segmentCount: pinCarousel.segmentCount(count: pinned.count),
                activeSegment: pinCarousel.activeSegment(count: pinned.count),
                isMultiple: pinned.count > 1,
                isJumping: controller.isJumping,
                onTap: openPinnedBar,
                onList: openPinnedList
            )
        }
    }

    /// 顶栏：多选时“取消 · 已选择 n 条”，搜索时搜索框，否则聊天顶栏。
    @ViewBuilder
    private var topArea: some View {
        if let selection {
            V4TopBar(
                RedCodeL10n.format("v4_chat_selected_messages", selection.count),
                style: .bordered,
                leading: {
                    V4BarButton(.text(RedCodeL10n.string("chat_cancel"))) { exitSelection() }
                        .accessibilityIdentifier("chat.select.cancel")
                },
                trailing: { EmptyView() }
            )
        } else if searchState != nil {
            V4ChatSearchTopBar(
                query: searchQueryBinding,
                onSubmit: { runSearch(debounce: false) },
                onCancel: exitSearch
            )
        } else {
            header
        }
    }

    /// 底部：多选底栏 / 搜索结果条 / 输入区。
    @ViewBuilder
    private var bottomArea: some View {
        if let selection {
            V4SelectionBar(
                actions: selectionActions(selection),
                onForward: forwardSelection,
                onCopy: copySelection,
                onDelete: deleteSelection,
                onRecall: recallSelection
            )
        } else if let searchState {
            V4ChatSearchDock(state: searchState, onOlder: { stepSearch(older: true) }, onNewer: { stepSearch(older: false) })
        } else if isPeerAccountDeleted {
            // 019 FR-015：对方已注销，不能再发消息、语音与附件。
            V4ComposerBlockedBar(text: PeerAccountPresentation.composerPlaceholder)
        } else {
            composer
        }
    }

    // MARK: 顶栏（原型 `chat.js` 的 `view`：返回 + 未读数 · 标题与副标题 · 右侧头像）

    /// 021 FR-030：底部是正常输入栏（非多选、非会话内搜索、对方未注销、非编辑消息）时才接收拖放。
    var canAcceptDrop: Bool {
        selection == nil && searchState == nil && !isPeerAccountDeleted && messageActions.editingMessage == nil
    }

    /// 本页是 iPad 分栏右栏的根聊天页。
    var isSplitRoot: Bool { splitRootChatID != nil && splitRootChatID == chat.roomID }

    /// 资料页入口：私聊 / 收藏夹进聊天信息，群聊进群设置（均为现有页面）。头像与标题都能点。
    private var header: some View {
        V4TopBar(style: .bordered, leading: {
            if !isSplitRoot {
                V4BarButton(
                    .back(count: otherUnreadChatCount),
                    accessibilityLabel: RedCodeL10n.string("chat_back_to_chat_list")
                ) {
                    if let onBack { onBack() } else { dismiss() }
                }
                .accessibilityIdentifier("chat-back")
            }
        }, center: {
            infoLink(identifier: "chat-header-title") { headerTitle }
        }, trailing: {
            if makeMessageSearchController != nil {
                // 会话内搜索：顶栏切成搜索框，底部结果条上下跳转（原型 `chat/<id>/search`）。
                V4BarButton(.icon("search"), accessibilityLabel: RedCodeL10n.string("chat_search_local_messages")) {
                    enterSearch()
                }
                .accessibilityIdentifier("chat-header-search")
            }
            infoLink(identifier: chat.roomType == .group ? "chat.group-settings" : "chat-actions-more") {
                V4ChatAvatarView(chat: chat, title: chatTitle, size: 36, context: avatarContext, showsPresence: false)
                    .accessibilityIdentifier("chat-header-avatar")
            }
            .accessibilityLabel(RedCodeL10n.string("v4_chat_open_info"))
        })
    }

    private var headerTitle: some View {
        V4ChatHeaderTitle(title: chatTitle, isMuted: liveChat.notificationMode == .muted) {
            // 011 T046：断网 / 连接慢时副标题换成“等待网络… / 连接中…”（设计稿 `chat.js` `subtitle` offline）。
            V4ConnectionAwareSubtitle(indicator: realtimeController.connectionIndicator) {
                // D14：对方正在输入时副标题换成“正在输入…”（私聊）/“<名字> 正在输入…”（群聊）。
                V4TypingAwareSubtitle(
                    tracker: realtimeController.typing,
                    roomID: chat.roomID,
                    isGroup: chat.roomType == .group,
                    nameFor: { userID in
                        groupMembers.first { $0.userID == userID }.map {
                            GroupPolicy.effectiveRemark(member: $0, remark: contactsController.friendRemarks[userID]) ?? $0.displayName
                        }
                    }
                ) {
                    headerSubtitle
                }
            }
        }
    }

    /// 副标题：私聊为在线状态；群聊为成员数（只对群主 / 管理员显示，沿用 v3 的隐私规则，见 `V4ChatSubtitle`）。
    @ViewBuilder
    private var headerSubtitle: some View {
        switch chat.roomType {
        case .privateChat:
            V4PresenceStatusText(userID: chat.friendUserID)
        case .group:
            if let text = V4ChatSubtitle.groupMemberCount(policy: groupPolicy, memberCount: groupMembers.count) {
                V4ChatHeaderSubtitle(text: text)
                    .accessibilityIdentifier("chat-header-members")
            }
        case .favorite, .unknown:
            EmptyView()
        }
    }

    /// 包一层到资料页的导航；没有可去的页面（群聊但没有群管理能力）时原样显示。
    @ViewBuilder
    private func infoLink<Label: View>(identifier: String, @ViewBuilder label: () -> Label) -> some View {
        if chat.roomType == .group {
            if let makeGroupManagementController {
                NavigationLink {
                    GroupSettingsView(
                        authController: authController,
                        chat: chat,
                        chatListController: chatListController,
                        realtimeController: realtimeController,
                        contactsController: contactsController,
                        controller: makeGroupManagementController(),
                        conversation: conversation
                    )
                    .withDirectContact(directContactActions)
                } label: {
                    label()
                }
                .buttonStyle(V4PressScaleStyle(scale: 0.97))
                .accessibilityIdentifier(identifier)
            } else {
                label()
            }
        } else {
            NavigationLink {
                ChatInfoView(
                    chat: chat,
                    title: chatTitle,
                    avatarContext: avatarContext,
                    searchDestination: makeMessageSearchController.map { make in
                        {
                            AnyView(MessageSearchView(
                                authController: authController,
                                chats: chatListController.chats,
                                initialRoomID: chat.roomID,
                                remarks: contactsController.friendRemarks,
                                controller: make()
                            ))
                        }
                    },
                    chatListController: chatListController,
                    rooms: chatServices?.rooms,
                    token: authController.session?.token,
                    conversation: conversation,
                    authController: authController,
                    contactsController: contactsController,
                    onChatDeleted: {
                        let realtime = realtimeController
                        let list = chatListController
                        Task { await realtime.syncRooms(list.chats.map(\.roomID), pruneMissing: true) }
                        if isSplitRoot { chatPresenter?.close() } else if let onBack { onBack() } else { dismiss() }
                    }
                )
            } label: {
                label()
            }
            .buttonStyle(V4PressScaleStyle(scale: 0.97))
            .accessibilityIdentifier(identifier)
        }
    }

    // MARK: 菜单 / 翻译 / 滚动定位的状态绑定

    private var translatePickerBinding: Binding<ChatMessageRoute?> {
        Binding(
            get: { translatePickerMessageID.map(ChatMessageRoute.init(messageID:)) },
            set: { translatePickerMessageID = $0?.messageID }
        )
    }
}

/// 聊天页底部的错误提示条：玻璃胶囊 + 警示图标 + 文字 + 关闭。
struct V4ChatErrorBanner: View {
    let message: String
    let onClose: () -> Void

    @Environment(\.v4Theme) private var theme

    var body: some View {
        HStack(spacing: 10) {
            V4Icon("alert", size: .sm).foregroundColor(theme.colors.danger)
            Text(verbatim: message)
                .font(theme.font(.sm))
                .foregroundColor(theme.colors.text)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
            Button(action: onClose) {
                V4Icon("close", size: .sm)
                    .foregroundColor(theme.colors.icon)
                    .frame(width: 34, height: 34)
                    .contentShape(Circle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel(RedCodeL10n.string("chat_close"))
        }
        .padding(.leading, 14)
        .padding(.trailing, 6)
        .padding(.vertical, 6)
        .background(V4GlassBackground(RoundedRectangle(cornerRadius: 16, style: .continuous), style: .panel))
    }
}

// MARK: - 消息里的群邀请链接（011 FR-027）

extension ChatDetailView {
    /// 有群管理能力时，点消息里的 `/g/<code>` 链接进应用内加群页。
    var inviteLinkOpener: (@MainActor @Sendable (String) -> Void)? {
        guard makeGroupManagementController != nil else { return nil }
        let route = $route
        return { code in route.wrappedValue = .inviteJoin(V4InviteJoinRoute(code: code)) }
    }

    @ViewBuilder
    func inviteJoinDestination(_ inviteRoute: V4InviteJoinRoute) -> some View {
        if let makeGroupManagementController {
            makeGroupManagementController().joinDestination(code: inviteRoute.code, authController: authController) { joined in
                // 从聊天里加群：写入会话列表后回到当前聊天，并提示到会话列表查看。
                try? chatListController.upsertChatSummary(joined)
                route = nil
                toastMessage = RedCodeL10n.string("v4_groups_join_done")
            }
        }
    }
}
