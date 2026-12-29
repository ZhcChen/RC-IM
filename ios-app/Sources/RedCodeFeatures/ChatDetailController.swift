import Foundation
import ImageIO
import Combine
import RedCodeCore
import RedCodeNetworking
import RedCodeStorage

/// 带 `@Published` 后备存储的属性（`_xxx`）在公开属性的 setter 里做同值去重：写入值与当前值相等时不赋值，
/// 不触发 `objectWillChange`，避免“同值重复写入”让整个聊天页 body 白白重算（iPhone 点输入框卡顿的放大器）。
/// 比较用完整 `==`（`ChatMessage` 合成的 `==`，不含 `rawPayload`），成本 O(n)，但只发生在写入时、远低于一次 body 重算。
@MainActor
public final class ChatDetailController: ObservableObject {
    public private(set) var roomID: String {
        get { _roomID }
        set { if _roomID != newValue { _roomID = newValue } }
    }
    @Published private var _roomID: String = ""
    public private(set) var messages: [ChatMessage] {
        get { _messages }
        set { if _messages != newValue { _messages = newValue } }
    }
    @Published private var _messages: [ChatMessage] = []
    /// 本人在本会话撤回的纯文本原文（消息 ID → 原文），撤回胶囊据此显示“重新编辑”（011 T052；只在内存里）。
    public private(set) var recalledDrafts: [String: String] {
        get { _recalledDrafts }
        set { if _recalledDrafts != newValue { _recalledDrafts = newValue } }
    }
    @Published private var _recalledDrafts: [String: String] = [:]
    public private(set) var isLoading: Bool {
        get { _isLoading }
        set { if _isLoading != newValue { _isLoading = newValue } }
    }
    @Published private var _isLoading: Bool = false
    /// 有缓存后的后台静默刷新态（不遮挡缓存消息）。
    public private(set) var isSyncing: Bool {
        get { _isSyncing }
        set { if _isSyncing != newValue { _isSyncing = newValue } }
    }
    @Published private var _isSyncing: Bool = false
    private var primedRoomID: String?
    /// `isLoading` 的变化流（订阅即给出当前值，与 `$isLoading` 语义相同；去重后同值不重复发出）。
    public var isLoadingPublisher: AnyPublisher<Bool, Never> { $_isLoading.eraseToAnyPublisher() }
    public private(set) var isSending: Bool {
        get { _isSending }
        set { if _isSending != newValue { _isSending = newValue } }
    }
    @Published private var _isSending: Bool = false
    public private(set) var errorMessage: String? {
        get { _errorMessage }
        set { if _errorMessage != newValue { _errorMessage = newValue } }
    }
    @Published private var _errorMessage: String?
    public private(set) var quotedMessage: ChatMessage? {
        get { _quotedMessage }
        set { if _quotedMessage != newValue { _quotedMessage = newValue } }
    }
    @Published private var _quotedMessage: ChatMessage?
    /// 当前附件上传的进度/失败/取消状态（输入区 `UploadProgressBar` 使用）。
    public private(set) var uploadState: UploadAttemptState {
        get { _uploadState }
        set { if _uploadState != newValue { _uploadState = newValue } }
    }
    @Published private var _uploadState: UploadAttemptState = .idle
    /// 本房间置顶消息（最近置顶在前，来自 `GET /rooms/{id}/pinned-messages`；旧服务端回退为扫描已加载消息）。
    public private(set) var pinnedMessages: [ChatMessage] {
        get { _pinnedMessages }
        set { if _pinnedMessages != newValue { _pinnedMessages = newValue } }
    }
    @Published private var _pinnedMessages: [ChatMessage] = []
    /// 跳转到未加载的消息时拉取的 `around_id` 上下文窗口（时间升序）。非 nil 时列表展示该窗口，
    /// 不写入本地缓存，也不并入最新消息页；“回到最新消息”后清空。
    public private(set) var contextMessages: [ChatMessage]? {
        get { _contextMessages }
        set { if _contextMessages != newValue { _contextMessages = newValue } }
    }
    @Published private var _contextMessages: [ChatMessage]?
    /// 每次跳转都换一个 nonce，同一条消息连续点击也会重新滚动并高亮。
    public private(set) var jumpRequest: ChatJumpRequest? {
        get { _jumpRequest }
        set { if _jumpRequest != newValue { _jumpRequest = newValue } }
    }
    @Published private var _jumpRequest: ChatJumpRequest?
    /// 跳转失败的本地化提示（目标已删除/不可见）。
    public private(set) var jumpNotice: String? {
        get { _jumpNotice }
        set { if _jumpNotice != newValue { _jumpNotice = newValue } }
    }
    @Published private var _jumpNotice: String?
    public private(set) var isJumping: Bool {
        get { _isJumping }
        set { if _isJumping != newValue { _isJumping = newValue } }
    }
    @Published private var _isJumping: Bool = false
    /// 更早历史分页（`before_id`）拉到的消息（时间升序，与 [messages] 不重叠）：只在内存里，不写本地缓存，
    /// 离开 / 重新进入房间时清空。聊天时间线滚到顶部时由 `ChatDetailView` 调用 [loadOlderMessages]。
    public private(set) var olderMessages: [ChatMessage] {
        get { _olderMessages }
        set { if _olderMessages != newValue { _olderMessages = newValue } }
    }
    @Published private var _olderMessages: [ChatMessage] = []
    /// 更早历史分页状态（进入房间后按最新页是否满页给出 `.more` / `.exhausted`）。
    public private(set) var olderHistoryState: ChatOlderHistoryState {
        get { _olderHistoryState }
        set { if _olderHistoryState != newValue { _olderHistoryState = newValue } }
    }
    @Published private var _olderHistoryState: ChatOlderHistoryState = .exhausted

    /// 已读上报闸门（018 T026）：共享层自动上报已读（进入房间、当前房间收到新消息）之前询问；返回 false 时不发请求，
    /// `ChatRealtimeController` 也不清零会话列表未读，由调用方按自己的条件（如桌面端窗口焦点）上报。
    /// nil（默认，iOS 不设置）= 一律上报，与之前行为一致。
    public var readReportGate: ChatReadReportGate?
    /// 缺口补拉（018 T026）：为 true 时进入房间从本地缓存最新一条起、WebSocket 重新鉴权时从断线前最新一条起按
    /// `since_id` 多页补拉（断线超过一页时最新页之外的缺口）。默认 false（iOS 不开启，只重拉最新一页）。
    public var fillsHistoryGaps = false
    /// 019：已删除消息的原文可见规则（由权益决定，应用层在权益变化时更新；默认未开通）。
    public private(set) var retentionPolicy: MessageRetentionPolicy = .hidden
    /// 019：仅自己删除、批量撤回、对方操作事件等新接口；未注入时相关操作只做本地处理或不可用。
    public var messagingGapsAPI: (any MessagingGapsAPIService)?
    /// 019：私聊对方的操作（清空、删除聊天、删好友），开通 `chat.peer_history_view` 时读取，用于会话内提示。
    public private(set) var peerEvents: RoomPeerEvents {
        get { _peerEvents }
        set { if _peerEvents != newValue { _peerEvents = newValue } }
    }
    @Published private var _peerEvents: RoomPeerEvents = .empty
    /// 019 FR-015：发送返回 40306（对方已注销）后为 true，会话页立即切到禁用态；换房间时复位。
    public private(set) var peerAccountDeletedBySend: Bool {
        get { _peerAccountDeletedBySend }
        set { if _peerAccountDeletedBySend != newValue { _peerAccountDeletedBySend = newValue } }
    }
    @Published private var _peerAccountDeletedBySend: Bool = false
    /// 发送返回 40306 时回调（应用层把会话列表里的私聊标为已注销）。
    public var onPeerAccountDeleted: (@MainActor (_ roomID: String) -> Void)?
    /// 历史分页与补拉的计数（诊断与测试用）。
    public private(set) var historySyncStats = ChatHistorySyncStats()
    private var isCatchingUp = false
    private var catchUpPending = false
    /// 017：每房间序号同步状态（同一本地缓存与实时控制器共用同一份，见 `RoomSeqBook.shared(for:)`）。
    public var seqBook: RoomSeqBook
    /// 乱序窗口与退避的等待（测试替换成立即返回）。
    public var seqSleep: @MainActor (TimeInterval) async -> Void = { seconds in
        try? await Task.sleep(nanoseconds: UInt64(max(seconds, 0) * 1_000_000_000))
    }
    /// 服务端没有 `messages/sync`（旧版本）：本控制器生命周期内不再请求，回退 `since_id` / 最新一页的旧逻辑。
    private(set) var seqSyncUnsupported = false

    /// 重新探测服务端是否支持 `messages/sync`（重新 `authed`、换账号时调用：服务端可能已升级 / 换了环境）。
    public func resetSeqSyncSupport() { seqSyncUnsupported = false }
    private var isSeqSyncing = false
    /// 每次切房间 / 离开 / 清空时递增：迟到的旧补拉（已被取消）不得清掉新补拉的单飞标志与任务引用。
    private(set) var seqGeneration = 0
    /// 时钟（可注入）：瞬时失败的降级判定用。
    var seqNow: () -> Date = { Date() }
    /// 本进程内已确认永久无法解析的占位（重试解密得到永久失败），回填不再为它们卡住缺口。
    var seqUnrecoverablePlaceholders: Set<String> = []
    /// 缺口回填的 sync 请求冷却：同一缺口边界在冷却内不重复请求，避免上拉自动触发后变成热循环。
    var seqGapFetchRecord: (room: String, from: Int64, to: Int64, at: Date)?
    static let seqGapFetchCooldown: TimeInterval = 30
    /// 回填时被丢弃（无法解码）的消息卡住的缺口下沿：缺口起点等于它时，不能因为时间线已有更小序号就当作补齐。
    var seqGapDropBlockedFrom: (room: String, from: Int64)?
    /// 最近一次“本页失败位置”计数的结果（测试用：同页只计一次）。
    private(set) var seqLastPageAttempts = 0
    private var seqSyncPending = false
    private var seqGapTask: Task<Void, Never>?
    private var seqRetryTask: Task<Void, Never>?
    /// 已排了一次退避重试、还没到点执行（同一时刻只排一个）。
    private var seqRetryWaiting = false
    private var latestToken = ""
    /// 服务端是否保存消息（离线对账前判断，5 分钟缓存）。
    private var cachedServerStoresMessages: (value: Bool, at: Date)?

    /// 列表当前展示的消息：上下文窗口优先，否则为更早历史页 + 最新消息页（没有更早历史时就是最新消息页）。
    public var displayedMessages: [ChatMessage] {
        if let contextMessages { return contextMessages }
        return olderMessages.isEmpty ? messages : timelineMessages
    }
    /// 更早历史页 + 最新消息页（时间升序，按 ID 去重，最新页优先）。
    public var timelineMessages: [ChatMessage] {
        guard !olderMessages.isEmpty else { return messages }
        let latestIDs = Set(messages.map(\.id))
        return (olderMessages.filter { !latestIDs.contains($0.id) } + messages).roomOrdered()
    }
    public var isViewingContext: Bool { contextMessages != nil }
    public var latestPinnedMessage: ChatMessage? { pinnedMessages.first }

    /// 跳转时 `around_id` 拉取的条数（服务端返回目标 + 前约一半 + 后约一半）。
    static let jumpContextLimit = 50
    private var jumpNonce = 0
    private var pinnedRefreshGeneration = 0
    /// 旧服务端没有置顶列表接口（404）后，本次进入房间内不再请求，改为扫描已加载消息。
    private var pinnedEndpointUnsupported = false

    public var canSend: Bool {
        !roomID.isEmpty && !isSending
    }

    public let polls: PollController?
    private let api: any ChatAPIService
    private let mediaAPI: (any MediaAPIService)?
    private let messageCacheStore: any MessageCacheStore
    private let attachmentCache: AttachmentFileCache?
    private let incomingResolver: any IncomingChatMessageResolving
    private let outgoingTextRouter: any OutgoingTextMessageRouting
    private let attachmentRouter: any AttachmentMessageRouting
    private let messageRuntime: (@Sendable () async throws -> MessageRuntimeSettings)?
    /// 明文发消息单次发送内的自动重试（016 P4）：每次尝试都带同一个 `idempotency_key`。
    private let sendRetryPolicy: MessageSendRetryPolicy
    private var currentUserID = ""
    private var peerUserID: String?
    /// 已通过可解码校验的缩略图 key（避免滑出再滑回时重复读整文件做双重校验）。
    private var validatedThumbnailKeys: Set<String> = []
    private var mediaContextGeneration = 0
    private var mediaUploadIntents: [String: MediaUploadIntent] = [:]
    /// 每条附件消息一个上传任务（按入队顺序串行执行：E2EE 发送链路一次只允许一条待发送消息）。
    private var uploadTasks: [String: Task<ChatMessage?, Error>] = [:]
    private var uploadQueueTail: Task<Void, Never>?
    private var activeUploadID: String?
    private var cancelIntents: [String: UploadCancelIntent] = [:]
    /// 气泡内的上传进度（按消息 ID）；不是 ObservableObject，进度变化只重绘对应进度子视图。
    public let uploadProgressHub = UploadProgressHub()
    private let backgroundExecution: any BackgroundExecutionProviding
    private let multipartUploaderOverride: MultipartUploader?
    private var cachedUploadPolicy: (policy: UploadPolicy, fetchedAt: Date, isFallback: Bool)?
    /// E2EE 附件需把明文与密文同时放入内存，超过该大小直接拒绝，避免 OOM。
    static let encryptedAttachmentMaxBytes: Int64 = 200 * 1_048_576

    public init(
        api: any ChatAPIService,
        pollAPI: (any PollAPIService)? = nil,
        messageCacheStore: any MessageCacheStore,
        mediaAPI: (any MediaAPIService)? = nil,
        attachmentCache: AttachmentFileCache? = nil,
        incomingResolver: (any IncomingChatMessageResolving)? = nil,
        outgoingTextRouter: (any OutgoingTextMessageRouting)? = nil,
        attachmentRouter: (any AttachmentMessageRouting)? = nil,
        messageRuntime: (@Sendable () async throws -> MessageRuntimeSettings)? = nil,
        multipartUploader: MultipartUploader? = nil,
        backgroundExecution: (any BackgroundExecutionProviding)? = nil,
        sendRetryPolicy: MessageSendRetryPolicy = .default
    ) {
        self.sendRetryPolicy = sendRetryPolicy
        self.multipartUploaderOverride = multipartUploader
        self.backgroundExecution = backgroundExecution ?? BackgroundExecutionDefaults.make()
        self.api = api
        self.polls = pollAPI.map { PollController(api: $0) }
        self.mediaAPI = mediaAPI
        self.messageCacheStore = messageCacheStore
        self.seqBook = RoomSeqBook.shared(for: messageCacheStore)
        self.attachmentCache = attachmentCache
        self.incomingResolver = incomingResolver ?? PlaintextIncomingMessageResolver()
        self.outgoingTextRouter = outgoingTextRouter ?? PlaintextOutgoingTextRouter()
        self.attachmentRouter = attachmentRouter ?? PlaintextAttachmentMessageRouter()
        self.messageRuntime = messageRuntime
        // 缓存被清空（退出登录、chat_deleted、房间被移除）：在途的补拉不能再把消息写回刚清空的库。
        messageCacheStore.observeClears { [weak self] clearedRoomID in
            guard let self else { return }
            if clearedRoomID == nil || clearedRoomID == self.roomID { self.cancelSeqWork() }
        }
    }

    /// 页面初始化或出现时同步调用：先把本机缓存的消息放进来；无缓存才置 `isLoading` 避免首帧闪空态，
    /// 有缓存则立即展示，后台 `enterRoom` 走无感知同步（`isSyncing`）。
    public func primeFromCache(roomID: String) {
        let roomID = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !roomID.isEmpty, self.roomID.isEmpty, primedRoomID != roomID, messages.isEmpty else { return }
        primedRoomID = roomID
        if let cached = try? messageCacheStore.loadMessages(roomID: roomID).map(ChatMessage.init(cacheDraft:)).hydratingShellQuotes(), !cached.isEmpty {
            messages = cached.sortedByTimestamp()
            isLoading = false
        } else {
            isLoading = true
        }
    }

    public func enterRoom(
        roomID: String,
        token: String,
        currentUserID: String?,
        peerUserID: String? = nil,
        limit: Int = 50
    ) async throws {
        let roomID = roomID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !roomID.isEmpty else {
            return
        }

        if self.roomID != roomID || self.currentUserID != (currentUserID ?? "") {
            invalidateMediaContext()
            resetPinnedAndJumpState()
            peerAccountDeletedBySend = false
            if self.currentUserID != (currentUserID ?? "") { resetSeqSyncSupport() }
        }
        resetOlderHistory()
        cancelSeqWork()
        self.roomID = roomID
        latestToken = token
        self.currentUserID = currentUserID ?? ""
        self.peerUserID = peerUserID
        // 预取上传策略（5 分钟缓存），发送时预检不再等网络，本地气泡可立即出现。
        Task { [weak self] in _ = await self?.uploadPolicy(token: token) }
        let alreadyPrimed = (primedRoomID == roomID)
        primedRoomID = nil
        // 有缓存时走后台无感知刷新（isSyncing），不置 isLoading 遮挡已渲染消息。
        isLoading = messages.isEmpty
        isSyncing = true
        errorMessage = nil
        defer {
            isLoading = false
            isSyncing = false
        }

        do {
            // 若 `primeFromCache` 已预热本房间缓存，不再重复同步读库。
            if !alreadyPrimed || messages.isEmpty {
                let cached = try messageCacheStore.loadMessages(roomID: roomID).map(ChatMessage.init(cacheDraft:)).hydratingShellQuotes()
                if !cached.isEmpty {
                    messages = cached.sortedByTimestamp()
                    isLoading = false
                }
            }
            // 缺口补拉的游标：缓存里最新一条已确认消息（离线期间超过一页时，它和最新页之间可能有缺口）。
            let cachedCursorID = fillsHistoryGaps ? ChatHistorySync.cursor(in: messages)?.id : nil
            // 投票配置（一次运行时检查请求）与最新一页互不依赖，后台并行完成，不拖住消息显示与落点。
            Task { [polls] in
                await polls?.configure(roomID: roomID, token: token, userID: currentUserID ?? "")
            }

            let remote = try await api.loadMessages(
                roomID: roomID,
                token: token,
                limit: limit,
                beforeID: nil,
                sinceID: nil
            )
            var resolvedRemote: [ChatMessage] = []
            for message in remote {
                let cachedMessage = messages.first { $0.id == message.id }
                resolvedRemote.append(
                    try await incomingResolver.resolve(
                        message,
                        source: .history,
                        accountID: self.currentUserID,
                        token: token,
                        cachedMessage: cachedMessage
                    )
                )
            }
            messages = ChatDetailController.mergeMessages(current: messages, incoming: resolvedRemote)
            await reconcileLatestWindow(remote: resolvedRemote, limit: limit)
            try persist()
            setOlderHistoryState(remote.count >= limit ? .more : .exhausted)
            // 017：服务端带房间序号时按序号追平（取代 since_id）；没有序号 / 旧服务端回退旧逻辑。
            let seqEngaged = await alignSequenceAfterLatestPage(remote: resolvedRemote, token: token)
            if !seqEngaged, let cachedCursorID, remote.count >= limit, !remote.contains(where: { $0.id == cachedCursorID }) {
                await catchUpMissedMessages(token: token, since: cachedCursorID, reloadsLatestOnOverflow: false)
            }
            // 消息已追平：先结束 loading / syncing，页面即可定位到未读分隔线 / 未读 @。
            // 已读上报与置顶栏不改变消息与落点，不让它们拖住首屏定位。
            isLoading = false
            isSyncing = false
            try await syncReadState(token: token, currentUserID: currentUserID)
            await refreshPinnedMessages(token: token)
        } catch {
            // 离线 / 失败：按已有（缓存）消息估计是否还有更早的；有缓存时保留正常聊天界面，不弹横幅覆盖。
            setOlderHistoryState(messages.count >= limit ? .more : .exhausted)
            if messages.isEmpty {
                errorMessage = RedCodeUserText.message(for: error)
            }
            throw error
        }
    }

    // MARK: 更早历史与缺口补拉（018 T026）

    /// 加载更早一页（`before_id` = 已加载里最早一条已确认消息）。返回时间线上方新增条数（含缺口按序号补回的）；未加载（不在可加载状态、
    /// 上下文窗口中、请求失败）返回 nil。新增为 0 或不满页即到头（服务端不认识 `before_id` 时会回退成最新页）。
    @discardableResult
    public func loadOlderMessages(token: String, pageSize: Int = ChatHistorySync.pageSize) async -> Int? {
        let room = roomID
        let account = currentUserID
        guard !room.isEmpty, !isViewingContext, olderHistoryState == .more || olderHistoryState == .failed else {
            return nil
        }
        guard let beforeID = ChatHistorySync.beforeID(in: timelineMessages) else {
            setOlderHistoryState(.exhausted)
            return nil
        }
        setOlderHistoryState(.loading)
        let olderBefore = olderMessages.count
        do {
            let page = try await api.loadMessages(roomID: room, token: token, limit: pageSize, beforeID: beforeID, sinceID: nil)
            guard roomID == room, currentUserID == account else { return nil }
            let known = Set(timelineMessages.map(\.id))
            var resolved: [ChatMessage] = []
            for message in page where !known.contains(message.id) {
                resolved.append(try await incomingResolver.resolve(
                    message, source: .history, accountID: account, token: token, cachedMessage: nil
                ))
            }
            guard roomID == room, currentUserID == account else { return nil }
            if !resolved.isEmpty {
                olderMessages = (resolved + olderMessages).roomOrdered()
            }
            var hasMore = ChatHistorySync.hasMoreOlder(pageCount: page.count, added: resolved.count, pageSize: pageSize)
            // 017：积压时只加载了最新一页并记录缺口边界；缺口没补回前不能判定“没有更早消息”。
            if await resolveGapWhileLoadingOlder(room: room, account: account, token: token, addedByPage: resolved.count) {
                hasMore = true
            }
            guard roomID == room, currentUserID == account else { return nil }
            setOlderHistoryState(hasMore ? .more : .exhausted)
            historySyncStats.olderPages += 1
            // 返回时间线上方实际新增的条数：before_id 那页为空、但缺口按序号补回了消息时也要算（视图据此保位、继续加载）。
            return max(0, olderMessages.count - olderBefore)
        } catch {
            guard roomID == room else { return nil }
            setOlderHistoryState(.failed)
            AppLog.warn("chat", "load older failed room=\(LogFormat.id(room))", error: error)
            return nil
        }
    }

    /// 从 `cursorID`（默认：最新消息页里最新一条已确认消息）起按 `since_id` 多页补拉，按 ID 合并进最新消息页。
    /// 超过 `maxPages` 页仍未追平时（`reloadsLatestOnOverflow`）改为只保留最新一页，避免带着缺口展示。
    /// 补拉进行中再次调用会合并为结束后从新游标再补一次。房间为空、没有游标或并入在途补拉时返回 nil。
    @discardableResult
    public func catchUpMissedMessages(
        token: String,
        since cursorID: String? = nil,
        pageSize: Int = ChatHistorySync.pageSize,
        maxPages: Int = ChatHistorySync.maxCatchUpPages,
        reloadsLatestOnOverflow: Bool = true
    ) async -> ChatCatchUpOutcome? {
        let room = roomID
        let account = currentUserID
        guard !room.isEmpty, let start = cursorID ?? ChatHistorySync.cursor(in: messages)?.id, !start.isEmpty else {
            return nil
        }
        if isCatchingUp {
            catchUpPending = true
            return nil
        }
        isCatchingUp = true
        historySyncStats.catchUpRuns += 1
        var outcome = ChatCatchUpOutcome()
        var current = start
        do {
            while true {
                let page = try await api.loadMessages(roomID: room, token: token, limit: pageSize, beforeID: nil, sinceID: current)
                guard roomID == room, currentUserID == account else { break }
                outcome.pages += 1
                var resolved: [ChatMessage] = []
                for message in page.roomOrdered() {
                    resolved.append(try await incomingResolver.resolve(
                        message, source: .history, accountID: account, token: token,
                        cachedMessage: self.message(withID: message.id)
                    ))
                }
                guard roomID == room, currentUserID == account else { break }
                if !resolved.isEmpty {
                    messages = Self.mergeMessages(current: messages, incoming: resolved)
                    try persist()
                    outcome.applied += resolved.count
                }
                let more = ChatHistorySync.shouldContinueCatchUp(page: page, previousCursorID: current, pageSize: pageSize)
                if let next = ChatHistorySync.nextCursor(after: page) { current = next.id }
                guard more else { break }
                if outcome.pages >= maxPages {
                    outcome.overflowed = true
                    break
                }
            }
            if outcome.overflowed, reloadsLatestOnOverflow, roomID == room, currentUserID == account {
                try await reloadLatestWindow(token: token, limit: pageSize)
            }
        } catch {
            outcome.failed = true
            AppLog.warn("chat", "catch-up failed room=\(LogFormat.id(room))", error: error)
        }
        historySyncStats.catchUpPages += outcome.pages
        historySyncStats.catchUpApplied += outcome.applied
        if outcome.overflowed { historySyncStats.catchUpOverflows += 1 }
        isCatchingUp = false
        AppLog.info(
            "chat",
            "catch-up room=\(LogFormat.id(room)) pages=\(outcome.pages) applied=\(outcome.applied) overflow=\(outcome.overflowed)"
        )
        if catchUpPending {
            catchUpPending = false
            if roomID == room, currentUserID == account {
                await catchUpMissedMessages(
                    token: token, pageSize: pageSize, maxPages: maxPages, reloadsLatestOnOverflow: reloadsLatestOnOverflow
                )
            }
        }
        return outcome
    }

    /// 补拉溢出：只保留最新一页（保留本地待发 / 失败消息），更早的改由分页按需加载。
    private func reloadLatestWindow(token: String, limit: Int) async throws {
        let room = roomID
        let account = currentUserID
        let latest = try await api.loadMessages(roomID: room, token: token, limit: limit, beforeID: nil, sinceID: nil)
        guard roomID == room, currentUserID == account else { return }
        var resolved: [ChatMessage] = []
        for message in latest {
            resolved.append(try await resolveDegrading(
                message, account: account, token: token, cachedMessage: self.message(withID: message.id)
            ))
        }
        guard roomID == room, currentUserID == account else { return }
        let local = messages.filter { $0.id.hasPrefix("local-") }
        messages = Self.mergeMessages(current: local, incoming: resolved)
        olderMessages = []
        setOlderHistoryState(latest.count >= limit ? .more : .exhausted)
        try persist()
    }

    private func resetOlderHistory() {
        if !olderMessages.isEmpty { olderMessages = [] }
        isCatchingUp = false
        catchUpPending = false
    }

    private func setOlderHistoryState(_ state: ChatOlderHistoryState) {
        if olderHistoryState != state { olderHistoryState = state }
    }

    public func refreshPollHistory(token: String) async {
        let room = roomID
        let account = currentUserID
        guard !room.isEmpty else { return }
        do {
            let incoming = try await api.loadMessages(roomID: room, token: token, limit: 50, beforeID: nil, sinceID: nil)
            guard roomID == room, currentUserID == account else { return }
            var resolved: [ChatMessage] = []
            for message in incoming {
                resolved.append(try await incomingResolver.resolve(message, source: .history, accountID: account,
                    token: token, cachedMessage: messages.first { $0.id == message.id }))
            }
            guard roomID == room, currentUserID == account else { return }
            messages = Self.mergeMessages(current: messages, incoming: resolved)
            // 断线重连（`authed`）后两端都会走到这里：以服务端最新窗口为准对账离线期间的删除类变化。
            await reconcileLatestWindow(remote: resolved, limit: 50)
            guard roomID == room, currentUserID == account else { return }
            try persist()
        } catch { if roomID == room { errorMessage = RedCodeUserText.message(for: error) } }
    }

    /// 服务端消息运行模式（是否持久化 / relay-only），供“清空聊天记录”入口判断；未配置或失败返回 nil。
    public func loadMessageRuntime() async -> MessageRuntimeSettings? {
        guard let messageRuntime else { return nil }
        return try? await messageRuntime()
    }

    public func leaveRoom() {
        cancelSeqWork()
        polls?.reset()
        invalidateMediaContext()
        resetOlderHistory()
        roomID = ""
        currentUserID = ""
        peerUserID = nil
        messages = []
        primedRoomID = nil
        isLoading = false
        isSyncing = false
        isSending = false
        errorMessage = nil
        quotedMessage = nil
        peerEvents = .empty
        peerAccountDeletedBySend = false
        resetPinnedAndJumpState()
    }

    public func quoteMessage(messageID: String) {
        quotedMessage = message(withID: messageID).flatMap { $0.isDeleted ? nil : $0 }
    }

    /// v4 转发页的附言：向另一个会话发一条纯文本。只在明文模式下使用（转发本身在端到端加密模式下不可用，
    /// 转发页也就不会出现）；不进入当前会话的本地消息列表。
    /// `originalText`：附言发送前翻译时发送人的原文（content 是译文）。
    public func sendPlainNote(
        toRoomID targetRoomID: String, content: String, originalText: String? = nil, token: String
    ) async throws -> ChatMessage? {
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, !targetRoomID.isEmpty else { return nil }
        if let originalText = originalText?.nilIfEmpty {
            return try await api.sendTextMessage(
                roomID: targetRoomID, content: trimmed, quotedMessageID: nil, idempotencyKey: nil,
                originalText: originalText, token: token
            )
        }
        return try await api.sendTextMessage(roomID: targetRoomID, content: trimmed, quotedMessageID: nil, token: token)
    }

    /// 按 ID 查找当前可见的消息（最新消息页优先，其次上下文窗口、更早历史页）。
    public func message(withID id: String) -> ChatMessage? {
        messages.first { $0.id == id } ?? contextMessages?.first { $0.id == id } ?? olderMessages.first { $0.id == id }
    }

    // MARK: 置顶消息与跳转

    /// 刷新置顶列表：进入房间、收到 `pin_update`、自己置顶/取消置顶后调用。
    /// 404（旧服务端无此接口）回退为扫描已加载消息；其它失败保留上次结果。
    public func refreshPinnedMessages(token: String) async {
        let room = roomID
        let account = currentUserID
        guard !room.isEmpty else { return }
        if pinnedEndpointUnsupported {
            pinnedMessages = locallyPinnedMessages()
            return
        }
        pinnedRefreshGeneration += 1
        let generation = pinnedRefreshGeneration
        do {
            let remote = try await api.fetchPinnedMessages(roomID: room, token: token)
            var resolved: [ChatMessage] = []
            for item in remote where !item.isDeleted {
                resolved.append(await resolveForDisplay(item, accountID: account, token: token))
            }
            guard roomID == room, currentUserID == account, generation == pinnedRefreshGeneration else { return }
            pinnedMessages = resolved
        } catch let failure as NetworkFailure where failure.kind == .notFound {
            guard roomID == room, currentUserID == account, generation == pinnedRefreshGeneration else { return }
            pinnedEndpointUnsupported = true
            pinnedMessages = locallyPinnedMessages()
        } catch {
            // 置顶栏刷新失败不打断聊天；保留上次结果。
        }
    }

    /// 跳转到指定消息：已加载则直接发出滚动请求；否则按 `around_id` 拉取上下文窗口再定位。
    /// 目标已删除或不可见（404 / 窗口里没有目标）时给出本地化提示。
    ///
    /// `reportsUnavailable` 为 false 时目标不可用也不弹“消息不可用”提示（024：打开会话落到未读 @ 失败时静默回落到第一条未读）。
    @discardableResult
    public func jumpToMessage(
        messageID: String, token: String, reportsUnavailable: Bool = true
    ) async -> ChatJumpOutcome {
        let room = roomID
        let account = currentUserID
        let targetID = messageID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !room.isEmpty, !targetID.isEmpty else { return .failed }
        jumpNotice = nil
        if messages.contains(where: { $0.id == targetID && !$0.isDeleted }) {
            contextMessages = nil
            emitJump(to: targetID)
            return .scrolled(targetID)
        }
        if contextMessages?.contains(where: { $0.id == targetID && !$0.isDeleted }) == true {
            emitJump(to: targetID)
            return .scrolled(targetID)
        }
        if contextMessages == nil, olderMessages.contains(where: { $0.id == targetID && !$0.isDeleted }) {
            emitJump(to: targetID)
            return .scrolled(targetID)
        }
        isJumping = true
        defer { isJumping = false }
        do {
            let window = try await api.loadMessagesAround(
                roomID: room,
                messageID: targetID,
                limit: Self.jumpContextLimit,
                token: token
            )
            guard roomID == room, currentUserID == account else { return .failed }
            // 旧服务端会忽略 around_id 只返回最新一页：窗口里没有目标就视为不可用。
            guard window.contains(where: { $0.id == targetID && !$0.isDeleted }) else {
                if reportsUnavailable { markJumpTargetUnavailable(targetID) }
                return .unavailable
            }
            var resolved: [ChatMessage] = []
            for item in window {
                resolved.append(await resolveForDisplay(item, accountID: account, token: token))
            }
            guard roomID == room, currentUserID == account else { return .failed }
            let loadedIDs = Set(messages.map(\.id))
            if resolved.contains(where: { loadedIDs.contains($0.id) }) {
                // 窗口与已加载消息相连：直接并入，不会在本地缓存里制造断档。
                messages = Self.mergeMessages(current: messages, incoming: resolved)
                contextMessages = nil
                try? persist()
            } else {
                contextMessages = resolved.sortedByTimestamp()
            }
            emitJump(to: targetID)
            return .loadedContext(targetID)
        } catch let failure as NetworkFailure where failure.kind == .notFound {
            guard roomID == room else { return .failed }
            if reportsUnavailable { markJumpTargetUnavailable(targetID) }
            return .unavailable
        } catch {
            guard roomID == room else { return .failed }
            errorMessage = RedCodeUserText.message(for: error)
            return .failed
        }
    }

    /// 离开上下文窗口回到最新消息页（不改动缓存）。
    public func returnToLatestMessages() {
        contextMessages = nil
    }

    public func clearJumpNotice() {
        jumpNotice = nil
    }

    private func emitJump(to messageID: String) {
        jumpNonce += 1
        jumpRequest = ChatJumpRequest(messageID: messageID, nonce: jumpNonce)
    }

    private func markJumpTargetUnavailable(_ messageID: String) {
        jumpNotice = RedCodeL10n.string("chat_pinned_message_unavailable")
        pinnedMessages.removeAll { $0.id == messageID }
    }

    private func resetPinnedAndJumpState() {
        pinnedMessages = []
        contextMessages = nil
        jumpRequest = nil
        jumpNotice = nil
        isJumping = false
        pinnedEndpointUnsupported = false
        pinnedRefreshGeneration += 1
    }

    private func resolveForDisplay(_ message: ChatMessage, accountID: String, token: String) async -> ChatMessage {
        let cached = self.message(withID: message.id)
            ?? (try? messageCacheStore.loadMessages(roomID: message.roomID))?
                .first { $0.id == message.id }
                .map(ChatMessage.init(cacheDraft:))
        return (try? await incomingResolver.resolve(
            message,
            source: .history,
            accountID: accountID,
            token: token,
            cachedMessage: cached
        )) ?? message
    }

    /// 旧服务端回退：已加载消息里的置顶项，按置顶时间倒序。
    private func locallyPinnedMessages() -> [ChatMessage] {
        var byID: [String: ChatMessage] = [:]
        for message in (contextMessages ?? []) + messages where message.isPinned && !message.isDeleted {
            byID[message.id] = message
        }
        return byID.values.sorted { ($0.pinnedAt ?? $0.timestamp) > ($1.pinnedAt ?? $1.timestamp) }
    }

    /// 本地已知的置顶状态变化先同步到置顶栏（服务端刷新随后校正）。
    private func applyLocalPinChange(messageID: String, isPinned: Bool) {
        if pinnedEndpointUnsupported {
            pinnedMessages = locallyPinnedMessages()
            return
        }
        if !isPinned {
            pinnedMessages.removeAll { $0.id == messageID }
        } else if let message = self.message(withID: messageID), !message.isDeleted {
            pinnedMessages.removeAll { $0.id == messageID }
            pinnedMessages.insert(message, at: 0)
        }
    }

    /// 同步修改上下文窗口与更早历史页里的同一条消息（两者都为空时不触发发布）。
    private func mapContext(_ transform: (ChatMessage) -> ChatMessage) {
        if !olderMessages.isEmpty { olderMessages = olderMessages.map(transform) }
        guard let contextMessages else { return }
        self.contextMessages = contextMessages.map(transform)
    }

    private func mapPinned(_ transform: (ChatMessage) -> ChatMessage) {
        pinnedMessages = pinnedMessages.map(transform)
    }

    public func clearQuote() {
        quotedMessage = nil
    }

    public func setErrorMessage(_ message: String?) {
        errorMessage = message
    }

    @discardableResult
    public func sendText(
        _ content: String,
        token: String,
        currentUserID: String,
        currentUserName: String = RedCodeL10n.string("nav_me"),
        linkPreviewToken: String? = nil,
        originalText: String? = nil
    ) async throws -> ChatMessage? {
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        // 发送前翻译：content 是译文，originalText 是发送人原文（只给自己看；失败重试沿用同一对值，不重复翻译）。
        let originalText = originalText?.nilIfEmpty
        guard !trimmed.isEmpty, !roomID.isEmpty else {
            return nil
        }

        let quote = quotedMessage?.asQuote
        quotedMessage = nil
        let pending = ChatMessage.pendingText(
            roomID: roomID,
            senderID: currentUserID,
            senderName: currentUserName,
            content: trimmed,
            quotedMessage: quote,
            originalText: originalText
        )
        messages = ChatDetailController.mergeMessages(current: messages, incoming: [pending])
        persistBestEffort()

        return notifySent(try await flushPendingMessage(
            localID: pending.id,
            content: trimmed,
            quotedMessageID: quote?.id,
            token: token,
            retry: false,
            linkPreviewToken: linkPreviewToken,
            originalText: originalText
        ))
    }

    /// 本设备发出的消息经 HTTP 确认已发送后回调（例如更新会话列表预览）。
    /// 服务端开启 `WS_SKIP_SENDER_DEVICE_ECHO` 后，发送设备不再收到自己消息的 WebSocket 回推，
    /// 会话列表只能靠这里更新。
    public var onMessageSent: ((ChatMessage) -> Void)?

    private func notifySent(_ message: ChatMessage?) -> ChatMessage? {
        if let message, message.status == .sent {
            onMessageSent?(message)
        }
        noteSequence(of: message)
        return message
    }

    @discardableResult
    public func sendPreparedMedia(
        files: [PreparedUploadFile], caption: String? = nil, token: String,
        currentUserID: String, currentUserName: String = RedCodeL10n.string("nav_me"),
        sticker: ChatStickerRef? = nil, captionOriginalText: String? = nil
    ) async throws -> ChatMessage? {
        notifySent(try await sendMediaIntent(files: files, caption: caption, token: token, currentUserID: currentUserID,
            currentUserName: currentUserName, retrying: nil, sticker: sticker, captionOriginalText: captionOriginalText))
    }

    /// 服务端上传策略（GET /system/upload-policy）；5 分钟缓存，拉取失败时用内置回退值（失败结果只缓存 1 分钟）。
    public func uploadPolicy(token: String) async -> UploadPolicy {
        if let cached = cachedUploadPolicy,
           Date().timeIntervalSince(cached.fetchedAt) < (cached.isFallback ? 60 : 300) {
            return cached.policy
        }
        if let mediaAPI, let policy = try? await mediaAPI.fetchUploadPolicy(token: token) {
            cachedUploadPolicy = (policy, Date(), false)
            return policy
        }
        let policy = cachedUploadPolicy?.policy ?? .fallback
        cachedUploadPolicy = (policy, Date(), true)
        return policy
    }

    /// 发送前本地预检：单文件、总量、数量超出策略时返回违规项。
    public func preflightViolation(files: [PreparedUploadFile], token: String) async -> UploadPolicyViolation? {
        let policy = await uploadPolicy(token: token)
        return policy.violation(for: files.map { ($0.mediaPartType, $0.size) })
    }

    /// 取消附件上传：`messageID` 为空时取消正在上传的那条（没有则取消全部排队项）。
    /// 消息保留为失败状态，可重试；用户主动取消会 abort 服务端分片会话（取消不可续传），不弹错误提示。
    public func cancelUpload(messageID: String? = nil) {
        let targets: [String]
        if let messageID {
            targets = [messageID]
        } else if let activeUploadID {
            targets = [activeUploadID]
        } else {
            targets = Array(uploadTasks.keys)
        }
        for id in targets {
            cancelIntents[id]?.abortSession = true
            uploadTasks[id]?.cancel()
        }
    }

    /// 丢弃一条未发出的本地失败消息，并清理其缓存的附件文件。
    public func discardFailedMessage(messageID: String) {
        guard let message = messages.first(where: { $0.id == messageID && $0.status == .failed }),
              message.id.hasPrefix("local-") else { return }
        uploadTasks[messageID]?.cancel()
        if let intent = mediaUploadIntents[messageID] {
            let cache = PickedAttachmentCache()
            intent.files.forEach { cache.remove($0) }
        }
        mediaUploadIntents[messageID] = nil
        uploadProgressHub.remove(messageID)
        messages = messages.filter { $0.id != messageID }
        try? persist()
    }

    /// 切到后台时系统即将回收：中断当前上传但保留分片会话，回到前台点重试即可续传。
    func interruptUploadsKeepingSessions() {
        for task in uploadTasks.values { task.cancel() }
    }

    private func multipartUploader(for mediaAPI: any MediaAPIService) -> MultipartUploader? {
        if let multipartUploaderOverride { return multipartUploaderOverride }
        guard let backend = mediaAPI as? any MultipartUploadBackend else { return nil }
        return MultipartUploader(backend: backend, store: FileMultipartResumeStore())
    }

    /// 每个附件消息的流程：先预检并立即显示本地气泡（排队中），再按顺序上传发送。
    private func sendMediaIntent(
        files: [PreparedUploadFile],
        caption: String? = nil,
        token: String,
        currentUserID: String,
        currentUserName: String,
        retrying: ChatMessage?,
        sticker: ChatStickerRef? = nil,
        captionOriginalText: String? = nil
    ) async throws -> ChatMessage? {
        guard let staged = try await stageMedia(
            files: files, caption: caption, token: token, currentUserID: currentUserID,
            currentUserName: currentUserName, retrying: retrying, sticker: sticker,
            captionOriginalText: captionOriginalText
        ) else { return nil }
        let previous = uploadQueueTail
        let localID = staged.localID
        let task = Task { [self] () -> ChatMessage? in
            _ = await previous?.value
            return try await runStagedMedia(staged, token: token, currentUserID: currentUserID)
        }
        uploadTasks[localID] = task
        let tail = Task { _ = try? await task.value }
        uploadQueueTail = tail
        defer {
            uploadTasks[localID] = nil
            cancelIntents[localID] = nil
            if activeUploadID == localID { activeUploadID = nil }
        }
        return try await withTaskCancellationHandler {
            try await task.value
        } onCancel: {
            task.cancel()
        }
    }

    private struct StagedMedia {
        let localID: String
        let pending: ChatMessage
        let files: [PreparedUploadFile]
        let caption: String?
        /// 说明文字发送前翻译时发送人的原文；与 `caption`（译文）一起沿用到重试。
        let captionOriginal: String?
        let quote: ChatMessageQuote?
        let generation: Int
        let roomID: String
        let accountID: String
        let sticker: ChatStickerRef?
    }

    private func stageMedia(
        files: [PreparedUploadFile],
        caption: String? = nil,
        token: String,
        currentUserID: String,
        currentUserName: String,
        retrying: ChatMessage?,
        sticker requestedSticker: ChatStickerRef? = nil,
        captionOriginalText: String? = nil
    ) async throws -> StagedMedia? {
        let caption = caption?.trimmingCharacters(in: .whitespacesAndNewlines).nilIfEmpty
        let captionOriginal = caption == nil ? nil : captionOriginalText?.nilIfEmpty
        guard !files.isEmpty, !roomID.isEmpty else {
            if let caption {
                _ = try await sendText(
                    caption, token: token, currentUserID: currentUserID, currentUserName: currentUserName,
                    originalText: captionOriginal
                )
            }
            return nil
        }
        guard mediaAPI != nil else {
            throw RedCodeError.configuration("MediaAPIService is required to send attachments")
        }
        if let violation = await preflightViolation(files: files, token: token) {
            let error = UploadPolicyViolationError(violation)
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }

        let quote = retrying?.quotedMessage ?? quotedMessage?.asQuote
        if retrying == nil { quotedMessage = nil }

        let localID = retrying?.id ?? "local-\(Date().timeIntervalSince1970)-\(UUID().uuidString)"
        // 贴纸只能是单张图片、不带说明（服务端规则）；重发时沿用首次发送的贴纸标识。
        let sticker = (requestedSticker ?? mediaUploadIntents[localID]?.sticker ?? retrying?.stickerRef)
            .flatMap { files.count == 1 && files[0].kind == .image && caption == nil ? $0 : nil }
        let pending = ChatMessage.pendingMedia(
            localID: localID,
            roomID: roomID,
            senderID: currentUserID,
            senderName: currentUserName,
            caption: caption,
            files: files,
            quotedMessage: quote,
            sticker: sticker,
            originalText: captionOriginal
        )
        if mediaUploadIntents[localID] == nil {
            mediaUploadIntents[localID] = MediaUploadIntent(
                files: files, caption: caption, captionOriginal: captionOriginal, sticker: sticker
            )
        }
        // 立即把本地气泡（本地缩略图/文件卡片 + 排队态进度）放进列表，不等任何网络往返。
        uploadProgressHub.enqueue(localID)
        cancelIntents[localID] = UploadCancelIntent()
        messages = ChatDetailController.mergeMessages(current: messages, incoming: [pending])
        errorMessage = nil
        try persist()
        return StagedMedia(
            localID: localID, pending: pending, files: files, caption: caption, captionOriginal: captionOriginal, quote: quote,
            generation: mediaContextGeneration, roomID: roomID, accountID: self.currentUserID, sticker: sticker
        )
    }

    private func runStagedMedia(_ staged: StagedMedia, token: String, currentUserID: String) async throws -> ChatMessage? {
        let localID = staged.localID
        let pending = staged.pending
        let files = staged.files
        let caption = staged.caption
        let captionOriginal = staged.captionOriginal
        let quote = staged.quote
        let uploadGeneration = staged.generation
        let uploadRoomID = staged.roomID
        let uploadAccountID = staged.accountID
        let progressItem = uploadProgressHub.progress(for: localID)
        guard let mediaAPI else {
            throw RedCodeError.configuration("MediaAPIService is required to send attachments")
        }
        let backgroundToken = backgroundExecution.begin(name: "redcode.attachment-upload") { [weak self] in
            self?.interruptUploadsKeepingSessions()
        }
        defer { backgroundExecution.end(backgroundToken) }
        activeUploadID = localID
        progressItem?.begin(fileCount: files.count)
        uploadState = .uploading(UploadProgressSnapshot(fileIndex: 0, fileCount: files.count, current: UploadProgress(sent: 0, total: 0)))
        defer {
            // 回到空闲：没有其它排队/进行中的上传时清掉全局状态。
            if uploadTasks.count <= 1, case .uploading = uploadState { uploadState = .idle }
            uploadProgressHub.remove(localID)
        }

        do {
            try Task.checkCancellation()
            let uploadBatch = try await upload(files: files, localID: localID, token: token, mediaAPI: mediaAPI)
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            let uploadedPending = pending.replacingParts(uploadBatch.uploaded.chatParts(sticker: staged.sticker))
            messages = messages.map { $0.id == localID ? uploadedPending : $0 }
            try persist()
            if uploadBatch.uploaded.contains(where: { $0.thumbnailKey != nil }) {
                try await requireThumbnailRuntime()
            }
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            // 最终“发消息”一步在同一时刻只允许一条（文本发送、E2EE 待发送槽位都是单飞）。
            while isSending { try await Task.sleep(nanoseconds: 50_000_000) }
            isSending = true
            defer { isSending = false }
            let retrySend = mediaUploadIntents[localID]?.sendAttempted ?? false
            mediaUploadIntents[localID]?.sendAttempted = true
            if let encryptedMessageID = try await attachmentRouter.send(
                roomID: roomID,
                peerUserID: peerUserID,
                parts: uploadBatch.encryptedParts,
                text: caption,
                retry: retrySend,
                quotedMessageID: quote?.id,
                accountID: self.currentUserID,
                token: token
            ) {
                try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                let sent = uploadedPending.replacingID(encryptedMessageID, status: .sent)
                incomingResolver.rememberResolved(sent, accountID: self.currentUserID)
                messages = ChatDetailController.mergeMessages(current: messages.filter { $0.id != localID }, incoming: [sent], matchingPending: false)
                try persist()
                mediaUploadIntents[localID] = nil
                uploadState = .idle
                return sent
            }
            guard uploadBatch.encryptedParts.isEmpty else {
                throw E2eeOutgoingMessageError("E2EE 附件上传期间 runtime 已变化")
            }
            let sent = try await sendRichMessageFallingBackFromSticker(
                content: caption,
                parts: uploadBatch.uploaded.outgoingParts(caption: nil, sticker: staged.sticker),
                quotedMessageID: quote?.id,
                idempotencyKey: MessageSendIdempotency.key(forLocalID: localID),
                originalText: captionOriginal,
                token: token
            )
            .replacingStatus(.sent)
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            messages = ChatDetailController.mergeMessages(current: messages.filter { $0.id != localID }, incoming: [sent], matchingPending: false)
            try persist()
            mediaUploadIntents[localID] = nil
            uploadState = .idle
            return sent
        } catch {
            guard mediaContextGeneration == uploadGeneration, roomID == uploadRoomID, self.currentUserID == uploadAccountID else { throw error }
            messages = messages.map {
                $0.id == localID ? $0.replacingStatus(.failed) : $0
            }
            // 用户取消不弹错误；其余错误走本地化映射，避免把 timeout 等原文展示给用户。
            uploadState = UploadAttemptState.from(error: error)
            errorMessage = UploadErrorMapper.isCancellation(error) ? nil : UploadErrorMapper.message(for: error)
            notePeerAccountDeleted(error)
            try persist()
            throw error
        }
    }

    /// 发富媒体消息；带贴纸标识时服务端校验失败（400：贴纸不存在 / 图片与记录不一致 / 参数不合法）
    /// 或无权使用（403）就去掉贴纸标识按普通图片再发一次——与 v3 发贴纸的方式相同，消息不丢。
    ///
    /// [idempotencyKey] 由本地待发消息 ID 派生（016 P4）：自动重试、贴纸降级重发与手动重发都用同一个键。
    /// 400/403 说明服务端没有落库，降级后沿用同一键不会命中旧消息。
    private func sendRichMessageFallingBackFromSticker(
        content: String?,
        parts: [OutgoingMessagePart],
        quotedMessageID: String?,
        idempotencyKey: String,
        originalText: String? = nil,
        token: String
    ) async throws -> ChatMessage {
        let roomID = roomID
        do {
            return try await sendRetryPolicy.run {
                try await api.sendRichMessage(
                    roomID: roomID, content: content, parts: parts, quotedMessageID: quotedMessageID,
                    idempotencyKey: idempotencyKey, originalText: originalText, token: token
                )
            }
        } catch let failure as NetworkFailure
            where parts.contains(where: { $0.sticker != nil }) && [400, 403].contains(failure.statusCode ?? 0) {
            return try await sendRetryPolicy.run {
                try await api.sendRichMessage(
                    roomID: roomID, content: content, parts: parts.map(\.withoutSticker), quotedMessageID: quotedMessageID,
                    idempotencyKey: idempotencyKey, originalText: originalText, token: token
                )
            }
        }
    }

    @discardableResult
    public func resendMessage(messageID: String, token: String) async throws -> ChatMessage? {
        notifySent(try await resendFailedMessage(messageID: messageID, token: token))
    }

    private func resendFailedMessage(messageID: String, token: String) async throws -> ChatMessage? {
        guard let failed = messages.first(where: { $0.id == messageID && $0.status == .failed }) else {
            return nil
        }
        if let intent = mediaUploadIntents[failed.id] {
            return try await sendMediaIntent(files: intent.files, caption: intent.caption, token: token,
                currentUserID: currentUserID, currentUserName: failed.senderName, retrying: failed,
                captionOriginalText: intent.captionOriginal ?? failed.originalText)
        }
        if failed.attachments.contains(where: { URL(string: $0.key)?.isFileURL == true }) {
            let files = try failed.parts.compactMap { part -> PreparedUploadFile? in
                guard let attachment = part.attachment, let url = URL(string: attachment.key), url.isFileURL else { return nil }
                return try MediaUploadPreparer.prepareFile(at: url, fileName: attachment.name, contentType: attachment.mimeType)
            }
            guard files.count == failed.attachments.count else { throw RedCodeError.storage(RedCodeL10n.string("chat_upload_state_incomplete")) }
            return try await sendMediaIntent(files: files, caption: failed.resendCaption, token: token,
                currentUserID: currentUserID, currentUserName: failed.senderName, retrying: failed,
                captionOriginalText: failed.originalText)
        }
        if !failed.attachments.isEmpty {
            if failed.attachments.contains(where: { $0.thumbnailKey != nil }) {
                try await requireThumbnailRuntime()
            }
            if let encryptedMessageID = try await attachmentRouter.send(
                roomID: roomID,
                peerUserID: peerUserID,
                parts: [],
                text: failed.resendCaption,
                retry: true,
                quotedMessageID: failed.quotedMessage?.id,
                accountID: currentUserID,
                token: token
            ) {
                let sent = failed.replacingID(encryptedMessageID, status: .sent)
                incomingResolver.rememberResolved(sent, accountID: currentUserID)
                messages = ChatDetailController.mergeMessages(current: messages, incoming: [sent])
                try persist()
                return sent
            }
            let sent = try await sendRichMessageFallingBackFromSticker(
                content: failed.resendCaption,
                parts: failed.outgoingPartsForResend(),
                quotedMessageID: failed.quotedMessage?.id,
                idempotencyKey: MessageSendIdempotency.key(forLocalID: failed.id),
                originalText: failed.originalText,
                token: token
            )
            .replacingStatus(.sent)
            // 按本地 ID 精确替换：服务端重复返回（或 WebSocket 已先推送）同 id 消息时只合并成一条。
            messages = ChatDetailController.mergeMessages(
                current: messages.filter { $0.id != failed.id }, incoming: [sent], matchingPending: false
            )
            try persist()
            return sent
        }
        return try await flushPendingMessage(
            localID: failed.id,
            content: failed.content,
            quotedMessageID: failed.quotedMessage?.id,
            token: token,
            retry: true,
            originalText: failed.originalText
        )
    }

    public func applyIncomingMessage(_ message: ChatMessage) throws {
        guard message.roomID == roomID else {
            return
        }
        messages = ChatDetailController.mergeMessages(current: messages, incoming: [message])
        try persist()
    }

    /// 他人的 `message_read`：已读是水位语义，读到某条 = 之前的全部已读。
    ///
    /// 水位优先用事件的 `read_until_at`（[readUntil]）；旧服务端没有该字段时按点名消息的时间推断，
    /// 点名消息不在本地又没有水位时无法推断，保持原状（之后刷新由服务端按水位返回 `read`）。
    public func applyMessageRead(
        messageID: String,
        readerID: String,
        currentUserID: String?,
        readUntil: Date? = nil
    ) throws {
        guard !roomID.isEmpty, !messageID.isEmpty, readerID != currentUserID else {
            return
        }
        guard let watermark = readUntil ?? messages.first(where: { $0.id == messageID })?.timestamp else {
            return
        }
        messages = Self.applyingReadWatermark(
            messages,
            watermark: watermark,
            namedMessageID: messageID,
            currentUserID: currentUserID
        )
        try persist()
    }

    /// 把不晚于 [watermark] 的己方消息（以及服务端点名的那条己方消息）标为已读；只升不降。
    static func applyingReadWatermark(
        _ messages: [ChatMessage],
        watermark: Date,
        namedMessageID: String?,
        currentUserID: String?
    ) -> [ChatMessage] {
        guard let currentUserID else {
            return messages
        }
        return messages.map { message in
            guard message.senderID == currentUserID,
                  !message.isDeleted,
                  message.status != .read,
                  message.timestamp <= watermark || message.id == namedMessageID else {
                return message
            }
            return message.replacingStatus(.read)
        }
    }

    public func applyMessageUpdate(
        messageID: String,
        isDeleted: Bool,
        recalledByAdmin: Bool = false,
        reason: ChatMessageDeletedReason? = nil,
        deletedBy: String? = nil
    ) throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }
        let effectiveReason = reason ?? (recalledByAdmin ? .recalledByAdmin : .recalled)
        let retain = !recalledByAdmin && retentionPolicy.retains(effectiveReason)
        let transform: (ChatMessage) -> ChatMessage = {
            $0.replacingDeleted(recalledByAdmin: recalledByAdmin, reason: effectiveReason, deletedBy: deletedBy, retainOriginal: retain)
        }
        if isDeleted {
            // 引用了这条消息的其它消息：引用块改为占位（与服务端口径一致，被引用消息已删除时不带原文）。
            let quoteOrTransform: (ChatMessage) -> ChatMessage = {
                $0.id == messageID ? transform($0) : $0.replacingQuoteDeleted(ids: [messageID])
            }
            messages = messages.map(quoteOrTransform)
            mapContext(quoteOrTransform)
            if !olderMessages.isEmpty {
                olderMessages = olderMessages.map(quoteOrTransform)
            }
            pinnedMessages.removeAll { $0.id == messageID }
        }
        try persist()
    }

    /// 编辑成功后用服务端返回的消息覆盖本地同 ID 消息（批次 B：消息编辑）。
    public func applyEditedMessage(_ edited: ChatMessage) throws {
        guard !roomID.isEmpty, edited.roomID == roomID else {
            return
        }
        // 编辑响应里的 original_text 是权威值：服务端“没带则清空”，所以这里不能沿用 merged 的“nil 保留本地”。
        let applyEdit: (ChatMessage) -> ChatMessage = { local in
            var merged = local.merged(with: edited)
            merged.originalText = edited.isDeleted ? nil : edited.originalText
            return merged
        }
        mapContext { $0.id == edited.id ? applyEdit($0) : $0 }
        mapPinned { $0.id == edited.id ? applyEdit($0) : $0 }
        guard messages.contains(where: { $0.id == edited.id }) else {
            return
        }
        messages = messages.map { $0.id == edited.id ? applyEdit($0) : $0 }
        try persist()
    }

    /// WebSocket `message_update(update_type=edited)`：用新正文覆盖本地消息并打上“已编辑”标记（对照 Android `updateMessageEdited`）。
    public func applyMessageEdit(messageID: String, content: String, editedAt: Date?) throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }
        mapContext { $0.id == messageID ? $0.replacingEdited(content: content, editedAt: editedAt) : $0 }
        mapPinned { $0.id == messageID ? $0.replacingEdited(content: content, editedAt: editedAt) : $0 }
        guard messages.contains(where: { $0.id == messageID }) else {
            return
        }
        messages = messages.map { $0.id == messageID ? $0.replacingEdited(content: content, editedAt: editedAt) : $0 }
        try persist()
    }

    /// 清空聊天记录成功（或收到 `room_history_cleared`）后清掉缓存与当前页消息。
    /// 从聊天信息页触发时详情页可能已经因导航离开房间（`roomID` 为空），所以缓存始终按目标房间清理。
    public func applyHistoryCleared(roomID target: String? = nil) throws {
        let room = (target ?? roomID).trimmingCharacters(in: .whitespacesAndNewlines)
        guard !room.isEmpty else {
            return
        }
        try messageCacheStore.clear(roomID: room)
        if roomID.isEmpty || roomID == room {
            cancelSeqWork()
            messages = []
            quotedMessage = nil
            contextMessages = nil
            resetOlderHistory()
            setOlderHistoryState(.exhausted)
        }
    }

    public func applyPinUpdate(
        messageID: String,
        isPinned: Bool,
        pinnedAt: Date?,
        pinnedBy: String?
    ) throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }
        messages = messages.map { message in
            message.id == messageID
                ? message.replacingPinned(isPinned, pinnedAt: pinnedAt, pinnedBy: pinnedBy)
                : message
        }
        mapContext { message in
            message.id == messageID
                ? message.replacingPinned(isPinned, pinnedAt: pinnedAt, pinnedBy: pinnedBy)
                : message
        }
        applyLocalPinChange(messageID: messageID, isPinned: isPinned)
        try persist()
    }

    public func applyReactionSummaries(messageID: String, reactions: [MessageReactionSummary]) throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }
        messages = messages.map { message in
            message.id == messageID ? message.replacingReactions(reactions.visibleReactions()) : message
        }
        mapContext { $0.id == messageID ? $0.replacingReactions(reactions.visibleReactions()) : $0 }
        try persist()
    }

    /// 删除/撤回消息；`recalledByAdmin` 为 true 表示群主/管理员撤回他人消息，本地显示“消息已被管理员撤回”占位。
    public func deleteMessage(messageID: String, recalledByAdmin: Bool = false, token: String) async throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }

        let previous = messages
        let previousContext = contextMessages
        let previousOlder = olderMessages
        let previousPinned = pinnedMessages
        let reason: ChatMessageDeletedReason = recalledByAdmin ? .recalledByAdmin : .recalled
        let retain = !recalledByAdmin && retentionPolicy.retains(reason)
        if !recalledByAdmin, !retain, let original = message(withID: messageID), original.senderID == currentUserID,
           let text = V4RecallNotice.reeditableText(original) {
            recalledDrafts[messageID] = text
        }
        let transform: (ChatMessage) -> ChatMessage = {
            $0.replacingDeleted(recalledByAdmin: recalledByAdmin, reason: reason, deletedBy: self.currentUserID, retainOriginal: retain)
        }
        messages = messages.map { $0.id == messageID ? transform($0) : $0 }
        mapContext { $0.id == messageID ? transform($0) : $0 }
        pinnedMessages.removeAll { $0.id == messageID }
        try persist()

        do {
            let updated = try await api.deleteMessage(roomID: roomID, messageID: messageID, token: token)
            // 019 起撤回响应不带原文：保留原文时不用响应覆盖本地内容。
            if !retain {
                messages = ChatDetailController.mergeMessages(current: messages, incoming: [updated])
            }
            try persist()
        } catch {
            messages = previous
            contextMessages = previousContext
            if !previousOlder.isEmpty || !olderMessages.isEmpty { olderMessages = previousOlder }
            pinnedMessages = previousPinned
            recalledDrafts[messageID] = nil
            try persist()
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
    }

    /// 撤回胶囊“重新编辑”取用原文（取用后不再显示入口）。
    public func takeRecalledDraft(messageID: String) -> String? {
        recalledDrafts.removeValue(forKey: messageID)
    }

    public func setMessagePinned(messageID: String, pinned: Bool, token: String) async throws {
        guard !roomID.isEmpty, !messageID.isEmpty else {
            return
        }

        let previous = messages
        let previousContext = contextMessages
        let previousOlder = olderMessages
        let previousPinned = pinnedMessages
        messages = messages.map {
            $0.id == messageID ? $0.replacingPinned(pinned) : $0
        }
        mapContext { $0.id == messageID ? $0.replacingPinned(pinned) : $0 }
        applyLocalPinChange(messageID: messageID, isPinned: pinned)
        try persist()

        do {
            try await api.setMessagePinned(roomID: roomID, messageID: messageID, pinned: pinned, token: token)
            await refreshPinnedMessages(token: token)
        } catch {
            messages = previous
            contextMessages = previousContext
            if !previousOlder.isEmpty || !olderMessages.isEmpty { olderMessages = previousOlder }
            pinnedMessages = previousPinned
            try persist()
            // 403：无置顶权限（群主/管理员，或群设置允许成员置顶）；回滚乐观更新并给本地化提示。
            if let failure = error as? NetworkFailure, failure.kind == .forbidden {
                errorMessage = RedCodeL10n.string("group_pin_forbidden")
            } else {
                errorMessage = RedCodeUserText.message(for: error)
            }
            throw error
        }
    }

    /// 上报最新一条他人消息已读。返回 false 表示被 [readReportGate] 拦下（没有上报，调用方也不应清零未读）。
    @discardableResult
    public func markLatestIncomingRead(token: String, currentUserID: String?) async throws -> Bool {
        try await syncReadState(token: token, currentUserID: currentUserID)
    }

    /// 视口已读上报（015 FR-021）：读到 `message` 为止（服务端水位语义），不经 [readReportGate]；
    /// 失败原样抛出，由 `ChatViewportReadReporter` 分类退避。换房间后不再上报旧房间。
    public func reportViewportRead(_ message: ChatMessage, token: String) async throws {
        guard !roomID.isEmpty, message.roomID.isEmpty || message.roomID == roomID else { return }
        try await api.markMessagesAsRead(roomID: roomID, messageID: message.id, token: token)
    }

    /// 读到 `message` 后本机还能确定的剩余未读数：最新消息页里比它新的可计未读消息数。
    /// 查看跳转上下文时最新页与视口不连续，返回 nil（数不准，等服务端 `unread_count`）。
    public func remainingUnread(after message: ChatMessage, currentUserID: String) -> Int? {
        guard !isViewingContext else { return nil }
        let key = ChatViewportReadState.key(message)
        return timelineMessages.filter {
            ChatViewportReadState.isReportable($0, currentUserID: currentUserID) && ChatViewportReadState.key($0) > key
        }.count
    }

    /// 024：读到 `message` 后本机还能确定的剩余未读 @（数量与最早一条的 ID）；查看跳转上下文时返回 nil（数不准）。
    public func remainingUnreadMentions(after message: ChatMessage, currentUserID: String) -> (count: Int, firstID: String?)? {
        guard !isViewingContext else { return nil }
        let key = ChatViewportReadState.key(message)
        let rest = timelineMessages
            .filter { $0.mentions(userID: currentUserID) && ChatViewportReadState.key($0) > key }
            .sorted { ChatViewportReadState.key($0) < ChatViewportReadState.key($1) }
        return (rest.count, rest.first?.id)
    }

    public func toggleReaction(messageID: String, reactionKey: String, token: String) async throws {
        let reactionKey = reactionKey.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !roomID.isEmpty, !messageID.isEmpty, !reactionKey.isEmpty else {
            return
        }
        // 已删除（含按权益保留原文）的消息不能表态（服务端也会拒绝，019 FR-012）。
        if message(withID: messageID)?.isDeleted == true { return }
        let hasSelf = message(withID: messageID)?
            .reactions
            .first(where: { $0.reactionKey == reactionKey })?
            .hasSelf == true
        let summaries: [MessageReactionSummary]
        if hasSelf {
            summaries = try await api.removeMessageReaction(
                roomID: roomID,
                messageID: messageID,
                reactionKey: reactionKey,
                token: token
            )
        } else {
            summaries = try await api.addMessageReaction(
                roomID: roomID,
                messageID: messageID,
                reactionKey: reactionKey,
                token: token
            )
        }
        try applyReactionSummaries(messageID: messageID, reactions: summaries)
    }

    public func refreshReactions(messageID: String, token: String) async throws {
        // WS `reaction_update` 只是通知，这里总按服务端汇总覆盖（不做增量累加，重复投递的 add 不会让计数翻倍，011 T032 O1）。
        // 本地没有这条消息就不请求；请求期间换了房间或账号，结果丢弃。
        guard !roomID.isEmpty, !messageID.isEmpty, message(withID: messageID) != nil else {
            return
        }
        let room = roomID
        let account = currentUserID
        let summaries = try await api.fetchMessageReactions(roomID: room, messageID: messageID, token: token)
        guard roomID == room, currentUserID == account else { return }
        try applyReactionSummaries(messageID: messageID, reactions: summaries)
    }

    /// 预览图独立缓存；绝不把缩略图当作原附件的已下载状态。
    public func resolveAttachmentThumbnail(
        messageID: String,
        attachment: ChatMessageAttachment,
        token: String
    ) async throws -> URL? {
        guard let key = attachment.thumbnailKey, !key.isEmpty,
              let mediaAPI, let attachmentCache else { return nil }
        let generation = mediaContextGeneration
        let room = roomID
        let account = currentUserID
        // 先检查本地加密守卫与磁盘缓存，命中后直接返回，不因滚动触发 GET /settings/general，离线也可展示。
        guard try !attachmentRouter.encryptionRequired(accountID: account),
              try await !attachmentRouter.downloadIsEncrypted(messageID: messageID, objectKey: attachment.key, accountID: account) else { return nil }
        guard mediaContextGeneration == generation, roomID == room, currentUserID == account else { return nil }
        if let cached = try await attachmentCache.resolve(objectKey: key) {
            try requireUploadContext(roomID: room, accountID: account, generation: generation)
            if validatedThumbnailKeys.contains(key) {
                return cached.fileURL
            }
            let fileURL = cached.fileURL
            let ok = await Task.detached(priority: .userInitiated) {
                guard let bytes = try? Data(contentsOf: fileURL) else { return false }
                return Self.isDecodableThumbnail(bytes)
            }.value
            try requireUploadContext(roomID: room, accountID: account, generation: generation)
            if ok {
                validatedThumbnailKeys.insert(key)
                return fileURL
            }
            try await attachmentCache.remove(objectKey: key)
        }
        // 仅在真正需要发起网络下载前校验运行时模式。
        guard try await thumbnailRuntimeAllowed() else { return nil }
        try requireUploadContext(roomID: room, accountID: account, generation: generation)
        guard let url = try await mediaAPI.messageAttachmentDownloadURL(roomID: room, key: key, token: token, expiresInSeconds: 600) else { return nil }
        try requireUploadContext(roomID: room, accountID: account, generation: generation)
        let data = try await mediaAPI.download(from: url)
        guard mediaContextGeneration == generation, roomID == room, currentUserID == account else { return nil }
        let valid = await Task.detached(priority: .userInitiated) {
            Self.isDecodableThumbnail(data)
        }.value
        guard valid else { throw RedCodeError.storage(RedCodeL10n.string("chat_thumbnail_invalid")) }
        let saved = try await attachmentCache.save(objectKey: key, data: data, suggestedExtension: "jpg", mimeType: "image/jpeg")
        validatedThumbnailKeys.insert(key)
        try requireUploadContext(roomID: room, accountID: account, generation: generation)
        return saved.fileURL
    }

    private nonisolated static func isDecodableThumbnail(_ data: Data) -> Bool {
        guard !data.isEmpty, data.count <= MediaThumbnailGenerator.maximumBytes,
              let source = CGImageSourceCreateWithData(data as CFData, nil),
              let type = CGImageSourceGetType(source) as String?, ["public.jpeg", "public.png"].contains(type),
              let properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nil) as? [CFString: Any],
              let width = properties[kCGImagePropertyPixelWidth] as? Int,
              let height = properties[kCGImagePropertyPixelHeight] as? Int,
              (1...2048).contains(width), (1...2048).contains(height),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceThumbnailMaxPixelSize: 480,
              ] as CFDictionary) else { return false }
        return image.width > 0 && image.height > 0
    }

    private func invalidateMediaContext() {
        // 离开会话：中断上传但保留分片会话，下次进入重试可断点续传。
        for task in uploadTasks.values { task.cancel() }
        let interrupted = Set(mediaUploadIntents.keys)
        if !interrupted.isEmpty {
            messages = messages.map { interrupted.contains($0.id) ? $0.replacingStatus(.failed) : $0 }
            try? persist()
        }
        mediaContextGeneration += 1
        mediaUploadIntents = [:]
    }

    private func requireUploadContext(roomID: String, accountID: String, generation: Int) throws {
        guard mediaContextGeneration == generation, self.roomID == roomID, currentUserID == accountID else {
            throw RedCodeError.storage(RedCodeL10n.string("chat_upload_room_ended"))
        }
    }

    private func thumbnailRuntimeAllowed() async throws -> Bool {
        guard let messageRuntime else { return false }
        let runtime = try await messageRuntime()
        return runtime.serverStorageMode == "persist" && runtime.contentAuditMode == "plaintext"
    }

    private func requireThumbnailRuntime() async throws {
        guard try await thumbnailRuntimeAllowed(),
              try !attachmentRouter.encryptionRequired(accountID: currentUserID) else {
            throw E2eeOutgoingMessageError(RedCodeL10n.string("chat_message_mode_changed"))
        }
    }

    public func resolveAttachmentFile(
        messageID: String,
        attachment: ChatMessageAttachment,
        token: String
    ) async throws -> URL? {
        guard let mediaAPI, let attachmentCache else { return nil }
        let isEncrypted = try await attachmentRouter.downloadIsEncrypted(
            messageID: messageID,
            objectKey: attachment.key,
            accountID: currentUserID
        )
        if let cached = try await attachmentCache.resolve(objectKey: attachment.key) {
            return cached.fileURL
        }
        guard let downloadURL = try await mediaAPI.messageAttachmentDownloadURL(
            roomID: roomID,
            key: attachment.key,
            token: token,
            expiresInSeconds: 600
        ) else {
            return nil
        }
        if !isEncrypted {
            // 明文大视频/文件直接流式落盘，避免整块 Data 进内存引发 OOM。
            let tempURL = try await mediaAPI.downloadToFile(from: downloadURL)
            defer { try? FileManager.default.removeItem(at: tempURL) }
            let saved = try await attachmentCache.saveFile(
                objectKey: attachment.key,
                sourceURL: tempURL,
                suggestedExtension: URL(fileURLWithPath: attachment.key).pathExtension,
                mimeType: attachment.mimeType
            )
            return saved.fileURL
        }
        let downloaded = try await mediaAPI.download(from: downloadURL)
        let data: Data
        guard let decrypted = try await attachmentRouter.decryptDownload(
            roomID: roomID,
            messageID: messageID,
            objectKey: attachment.key,
            ciphertext: downloaded,
            accountID: currentUserID
        ) else {
            throw E2eeDirectMessageError("E2EE 附件解密结果缺失")
        }
        data = decrypted
        let cached = try await attachmentCache.save(
            objectKey: attachment.key,
            data: data,
            suggestedExtension: URL(fileURLWithPath: attachment.key).pathExtension,
            mimeType: attachment.mimeType
        )
        return cached.fileURL
    }

    /// 发送链路里的缓存写入：失败只记日志，不中断发送，也不让 `isSending` 卡在 true。
    /// 消息已在内存里、发送结果以服务端为准；缓存写入失败（磁盘满、数据库被锁）不应让整个会话发不了消息。
    private func persistBestEffort() {
        do {
            try persist()
        } catch {
            AppLog.warn("chat", "persist failed during send room=\(LogFormat.id(roomID))", error: error)
        }
    }

    private func flushPendingMessage(
        localID: String,
        content: String,
        quotedMessageID: String?,
        token: String,
        retry: Bool,
        linkPreviewToken: String? = nil,
        originalText: String? = nil
    ) async throws -> ChatMessage {
        messages = messages.map {
            $0.id == localID ? $0.replacingStatus(.sending) : $0
        }
        isSending = true
        errorMessage = nil
        persistBestEffort()

        do {
            if let encryptedMessageID = try await outgoingTextRouter.send(
                roomID: roomID,
                peerUserID: peerUserID,
                text: content,
                retry: retry,
                quotedMessageID: quotedMessageID,
                accountID: currentUserID,
                token: token
            ) {
                guard let pending = messages.first(where: { $0.id == localID }) else {
                    throw E2eeOutgoingMessageError("E2EE 本地 pending 消息缺失")
                }
                let sent = pending.replacingID(encryptedMessageID, status: .sent)
                incomingResolver.rememberResolved(sent, accountID: currentUserID)
                messages = ChatDetailController.mergeMessages(current: messages, incoming: [sent])
                persistBestEffort()
                isSending = false
                return sent
            }
            // 带链接预览 token（011 FR-022）时走 parts：token 只能放在 text 部件上，顶层 content 不支持。
            // 016 P4：幂等键由本地 ID 派生，自动重试与手动重发（含 App 重启后从缓存恢复）都是同一个键。
            let idempotencyKey = MessageSendIdempotency.key(forLocalID: localID)
            let roomID = roomID
            let sent: ChatMessage
            if let linkPreviewToken, !linkPreviewToken.isEmpty {
                sent = try await sendRetryPolicy.run {
                    try await api.sendRichMessage(
                        roomID: roomID,
                        content: nil,
                        parts: [.text(content, linkPreviewToken: linkPreviewToken)],
                        quotedMessageID: quotedMessageID,
                        idempotencyKey: idempotencyKey,
                        originalText: originalText,
                        token: token
                    )
                }
                .replacingStatus(.sent)
            } else {
                sent = try await sendRetryPolicy.run {
                    try await api.sendTextMessage(
                        roomID: roomID,
                        content: content,
                        quotedMessageID: quotedMessageID,
                        idempotencyKey: idempotencyKey,
                        originalText: originalText,
                        token: token
                    )
                }
                .replacingStatus(.sent)
            }
            // 按本地 ID 精确替换：服务端对重复请求返回首次那条（同 id），WebSocket 已先推送同 id 时也只保留一条；
            // 不再按内容匹配，避免误吞另一条同内容的待发消息。
            messages = ChatDetailController.mergeMessages(
                current: messages.filter { $0.id != localID }, incoming: [sent], matchingPending: false
            )
            persistBestEffort()
            isSending = false
            return sent
        } catch {
            messages = messages.map {
                $0.id == localID ? $0.replacingStatus(.failed) : $0
            }
            errorMessage = RedCodeUserText.message(for: error)
            notePeerAccountDeleted(error)
            persistBestEffort()
            isSending = false
            throw error
        }
    }

    private func upload(
        files: [PreparedUploadFile],
        localID: String,
        token: String,
        mediaAPI: any MediaAPIService
    ) async throws -> AttachmentUploadBatch {
        let uploadGeneration = mediaContextGeneration
        let uploadRoomID = roomID
        let uploadAccountID = currentUserID
        var uploaded: [UploadedMediaFile] = []
        var encryptedParts: [E2eeAttachmentPart] = []
        let initialEncryptionRequired = try attachmentRouter.encryptionRequired(accountID: currentUserID)
        if let initial = mediaUploadIntents[localID]?.encryptionRequired, initial != initialEncryptionRequired {
            throw E2eeOutgoingMessageError(RedCodeL10n.string("chat_message_mode_changed"))
        }
        mediaUploadIntents[localID]?.encryptionRequired = initialEncryptionRequired
        for (index, file) in files.enumerated() {
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            if let completed = mediaUploadIntents[localID]?.completed[index] {
                if completed.thumbnailKey != nil { try await requireThumbnailRuntime() }
                uploaded.append(completed)
                if let encrypted = mediaUploadIntents[localID]?.encrypted[index] { encryptedParts.append(encrypted) }
                continue
            }
            var thumbnailKey = mediaUploadIntents[localID]?.thumbnails[index]
            if thumbnailKey != nil { try await requireThumbnailRuntime() }
            if thumbnailKey == nil, !initialEncryptionRequired, (file.kind == .image || file.kind == .video), try await thumbnailRuntimeAllowed() {
                var staged = mediaUploadIntents[localID]?.pendingThumbnails[index]
                if staged == nil, let bytes = try await Task.detached(operation: { try MediaThumbnailGenerator.generate(for: file) }).value {
                    try await requireThumbnailRuntime()
                    try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                    let metadata = MediaUploadMetadata(
                        fileName: "thumbnail.jpg", contentType: "image/jpeg", fileSize: Int64(bytes.count),
                        hashValue: MediaUploadPreparer.sha256Hex(data: bytes),
                        hashAlgorithm: MediaUploadPreparer.sha256HashAlgorithm, purpose: "thumbnail"
                    )
                    let descriptor = try await mediaAPI.requestMessageAttachmentUpload(
                        roomID: uploadRoomID, partType: .image, metadata: metadata, token: token
                    )
                    try await requireThumbnailRuntime()
                    try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                    if let signature = descriptor.signature {
                        try await mediaAPI.upload(data: bytes, using: signature, defaultContentType: "image/jpeg")
                    }
                    try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                    staged = PendingThumbnailUpload(key: descriptor.key, bytes: bytes, metadata: metadata)
                    mediaUploadIntents[localID]?.pendingThumbnails[index] = staged
                }
                if let staged {
                    try await requireThumbnailRuntime()
                    try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                    try await mediaAPI.commitMessageAttachmentUpload(
                        roomID: uploadRoomID, key: staged.key, metadata: staged.metadata, token: token
                    )
                    try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
                    thumbnailKey = staged.key
                    mediaUploadIntents[localID]?.thumbnails[index] = staged.key
                    mediaUploadIntents[localID]?.pendingThumbnails[index] = nil
                    _ = try? await attachmentCache?.save(
                        objectKey: staged.key, data: staged.bytes, suggestedExtension: "jpg", mimeType: "image/jpeg"
                    )
                }
            }
            let metadata = file.uploadMetadata
            let signingMetadata = initialEncryptionRequired
                ? MediaUploadMetadata(
                    fileName: file.fileName,
                    contentType: file.contentType,
                    fileSize: file.size,
                    hashValue: nil,
                    hashAlgorithm: nil
                )
                : metadata
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            let progressItem = uploadProgressHub.progress(for: localID)
            let fileCount = files.count
            // 进度回调节流（≤12 次/秒）并只更新这条消息的进度对象，不触发整个聊天页重绘。
            let throttle = UploadProgressThrottle(interval: 0.08) { progress in
                Task { @MainActor in
                    progressItem?.update(fileIndex: index, fileCount: fileCount, progress: progress)
                }
            }
            let onProgress: @Sendable (UploadProgress) -> Void = { throttle.report($0) }
            // 明文大文件走服务端分片上传（并发 3 路、逐片重试、可断点续传）；E2EE 附件需整体加密，保持单次 PUT。
            var multipartKey: String?
            if !initialEncryptionRequired, let uploader = multipartUploader(for: mediaAPI), uploader.shouldUseMultipart(fileSize: file.size) {
                let intent = cancelIntents[localID]
                do {
                    let outcome = try await uploader.upload(
                        MultipartUploadRequest(
                            accountID: uploadAccountID, roomID: uploadRoomID, partType: file.mediaPartType,
                            fileURL: file.localURL, metadata: signingMetadata, token: token
                        ),
                        abortOnCancel: { intent?.abortSession ?? true },
                        progress: { progress in
                            Task { @MainActor in
                                progressItem?.update(fileIndex: index, fileCount: fileCount, progress: progress)
                            }
                        }
                    )
                    multipartKey = outcome.key
                } catch MultipartUploadError.unsupported {
                    // 服务端无分片接口：回退到单次流式 PUT。
                } catch MultipartUploadError.invalidPlan {
                    // 服务端分片规格超出客户端内存上限：回退到单次流式 PUT。
                }
            }
            let descriptor: DirectUploadDescriptor
            if let multipartKey {
                descriptor = DirectUploadDescriptor(key: multipartKey, signature: nil)
            } else {
                descriptor = try await mediaAPI.requestMessageAttachmentUpload(
                    roomID: roomID,
                    partType: file.mediaPartType,
                    metadata: signingMetadata,
                    token: token
                )
            }
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            guard try attachmentRouter.encryptionRequired(accountID: currentUserID) == initialEncryptionRequired else {
                throw E2eeOutgoingMessageError("E2EE 附件上传期间 runtime 已变化")
            }
            // 明文附件直接从文件流式直传（内存与文件大小无关）；E2EE 需整体加密，仍走内存并限制大小。
            var prepared: E2eePreparedAttachment?
            if initialEncryptionRequired {
                if file.size > Self.encryptedAttachmentMaxBytes {
                    throw UploadPolicyViolationError(.encryptedFileTooLarge(maxMB: Int(Self.encryptedAttachmentMaxBytes / 1_048_576)))
                }
                prepared = try attachmentRouter.prepareUpload(
                    roomID: roomID,
                    objectKey: descriptor.key,
                    name: file.fileName,
                    mimeType: file.contentType,
                    size: file.size,
                    partPosition: UInt32(index),
                    plaintext: try Data(contentsOf: file.localURL),
                    accountID: currentUserID
                )
            }
            if prepared != nil, descriptor.signature == nil {
                throw E2eeDirectMessageError("E2EE 附件上传签名缺失")
            }
            if let signature = descriptor.signature {
                if let ciphertext = prepared?.ciphertext {
                    try await mediaAPI.upload(data: ciphertext, using: signature, defaultContentType: file.contentType, progress: onProgress)
                } else {
                    try await mediaAPI.upload(fileURL: file.localURL, using: signature, defaultContentType: file.contentType, progress: onProgress)
                }
                throttle.flush()
            }
            let commitMetadata = prepared == nil
                ? metadata
                : MediaUploadMetadata(
                    fileName: file.fileName,
                    contentType: file.contentType,
                    fileSize: Int64(prepared?.ciphertext.count ?? 0),
                    hashValue: prepared.map { MediaUploadPreparer.sha256Hex(data: $0.ciphertext) },
                    hashAlgorithm: MediaUploadPreparer.sha256HashAlgorithm
                )
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            try await mediaAPI.commitMessageAttachmentUpload(
                roomID: roomID,
                key: descriptor.key,
                metadata: commitMetadata,
                token: token
            )
            try requireUploadContext(roomID: uploadRoomID, accountID: uploadAccountID, generation: uploadGeneration)
            if let attachmentCache {
                _ = try? await attachmentCache.saveFile(
                    objectKey: descriptor.key,
                    sourceURL: file.localURL,
                    suggestedExtension: file.localURL.pathExtension,
                    mimeType: file.contentType
                )
            }
            // 服务端消息替换本地消息时，用对象 key 命中本地缩略图，气泡不闪烁、不重复加载。
            LocalMediaPreviewCache.shared.alias(objectKey: descriptor.key, to: file.localURL.absoluteString)
            let completed = UploadedMediaFile(file: file, objectKey: descriptor.key, thumbnailKey: thumbnailKey)
            uploaded.append(completed)
            mediaUploadIntents[localID]?.completed[index] = completed
            if let prepared {
                encryptedParts.append(prepared.part)
                mediaUploadIntents[localID]?.encrypted[index] = prepared.part
            }
        }
        return AttachmentUploadBatch(uploaded: uploaded, encryptedParts: encryptedParts)
    }

    /// 返回 false 表示被 [readReportGate] 拦下；未设置闸门时总是 true（与之前一致：没有可上报的消息也视为已处理）。
    @discardableResult
    private func syncReadState(token: String, currentUserID: String?) async throws -> Bool {
        guard let currentUserID else {
            return readReportGate?(roomID, nil) ?? true
        }
        let latestIncoming = messages.last(where: { $0.senderID != currentUserID && !$0.isDeleted })
        if let readReportGate, !readReportGate(roomID, latestIncoming?.id) {
            return false
        }
        guard let latestIncoming else {
            return true
        }
        do {
            try await api.markMessagesAsRead(roomID: roomID, messageID: latestIncoming.id, token: token)
        } catch {
            // 已读同步不能阻塞消息浏览。
        }
        return true
    }

    private func persist() throws {
        guard !roomID.isEmpty else {
            return
        }
        try messageCacheStore.saveMessages(roomID: roomID, messages: messages.map(\.cacheDraft))
    }

    public static func mergeMessages(current: [ChatMessage], incoming: [ChatMessage], matchingPending: Bool = true) -> [ChatMessage] {
        var byID = Dictionary(uniqueKeysWithValues: current.filter { !$0.id.isEmpty }.map { ($0.id, $0) })
        for incomingMessage in incoming where !incomingMessage.id.isEmpty {
            var message = incomingMessage
            // 一条服务端消息只对应一条本地 pending（按发送顺序取最早的）：连续发送多条同内容附件消息时，
            // 不能把其它仍在排队/上传的 pending 一并吞掉；本地 pending 之间也不互相匹配。
            if matchingPending, !message.id.hasPrefix("local-"),
               let match = byID.values.filter({ $0.matchesPending(serverMessage: message) }).min(by: { $0.timestamp < $1.timestamp }) {
                byID.removeValue(forKey: match.id)
                // WS 回推不带 original_text：本机待发消息里的原文接到服务端那条上，避免闪没。
                if message.originalText == nil, !message.isDeleted { message.originalText = match.originalText }
            }
            if let previous = byID[message.id] {
                byID[message.id] = previous.merged(with: message)
            } else {
                byID[message.id] = message
            }
        }
        return Array(byID.values).hydratingShellQuotes().sortedByTimestamp()
    }
}

// MARK: - 019 删除 / 撤回 / 保留原文

extension ChatDetailController {
    /// 更新原文可见规则；权益收窄时立即擦除当前页与缓存里不应再显示的原文。
    public func setRetentionPolicy(_ policy: MessageRetentionPolicy) {
        guard policy != retentionPolicy else { return }
        let narrowed = (retentionPolicy.viewRecalled && !policy.viewRecalled)
            || (retentionPolicy.peerHistoryView && !policy.peerHistoryView)
        retentionPolicy = policy
        if !policy.peerHistoryView { peerEvents = .empty }
        if narrowed { try? purgeRetainedContent() }
    }

    /// 把当前页（含上下文窗口、更早历史、置顶）里按当前规则不应显示原文的已删除消息擦除，并写回缓存。
    public func purgeRetainedContent() throws {
        let policy = retentionPolicy
        let strip: (ChatMessage) -> ChatMessage = { message in
            message.needsRetentionPurge(policy) ? message.strippedOfRetainedContent() : message
        }
        messages = messages.map(strip)
        mapContext(strip)
        if !olderMessages.isEmpty { olderMessages = olderMessages.map(strip) }
        pinnedMessages.removeAll { $0.isDeleted }
        try persist()
    }

    /// 仅自己删除（019 FR-001）：乐观移除，成功后其他设备经 `messages_hidden` 同步；
    /// relay-only（409/40902）或未注入新接口时只做本地删除。未发出的本地消息直接丢弃。返回移除的条数。
    @discardableResult
    /// - `localOnlyIfUnsupported`：旧服务端（v3，接口 404/405 且无业务码，与其它 019 能力探测一致）上保留本地删除、不回滚。
    ///   只用于撤回占位等服务端已无内容的消息（审查发现 8）。
    public func hideMessages(_ messageIDs: [String], localOnlyIfUnsupported: Bool = false, token: String) async throws -> Int {
        let ids = Set(messageIDs.filter { !$0.isEmpty })
        guard !roomID.isEmpty, !ids.isEmpty else { return 0 }
        let room = roomID
        let previous = messages
        let previousContext = contextMessages
        let previousOlder = olderMessages
        let previousPinned = pinnedMessages
        let removed = (messages + (contextMessages ?? []) + olderMessages).filter { ids.contains($0.id) }.count
        removeLocally(ids)
        try persist()
        let serverIDs = ids.filter { !$0.hasPrefix("local-") }
        guard !serverIDs.isEmpty, let messagingGapsAPI else { return removed }
        do {
            for batch in Array(serverIDs).chunked(into: MessagingGapsAPIClient.batchLimit) {
                _ = try await messagingGapsAPI.hideMessages(roomID: room, messageIDs: batch, token: token)
            }
        } catch let failure as NetworkFailure where failure.isMessageRuntimeConflict {
            // relay-only：服务端不保存消息，只能本地删除。
        } catch let failure as NetworkFailure
                    where localOnlyIfUnsupported && failure.isMissingEndpoint && failure.serverCode == nil {
            // 旧服务端没有“仅自己删除”：撤回占位只做本地删除。
        } catch {
            guard roomID == room else { throw error }
            messages = previous
            contextMessages = previousContext
            olderMessages = previousOlder
            pinnedMessages = previousPinned
            try? persist()
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
        return removed
    }

    /// WebSocket `messages_hidden`（本人其他设备或本机的回推）。
    public func applyMessagesHidden(roomID target: String, messageIDs: [String]) throws {
        let ids = Set(messageIDs)
        guard !ids.isEmpty else { return }
        if roomID == target {
            removeLocally(ids)
            try persist()
        }
    }

    /// 批量撤回（019 FR-002，多选栏“撤回”）：逐条按服务端撤回规则，跳过的条目原样保留。
    public func recallMessages(_ messageIDs: [String], token: String) async throws -> MessageRecallBatchResult {
        let room = roomID
        let ids = messageIDs.filter { !$0.isEmpty && !$0.hasPrefix("local-") }
        guard !room.isEmpty, !ids.isEmpty, let messagingGapsAPI else {
            return MessageRecallBatchResult(roomID: room, recalledIDs: [])
        }
        var recalled: [String] = []
        var skipped: [MessageRecallBatchResult.Skipped] = []
        var drafts: [String: String] = [:]
        if !retentionPolicy.retains(.recalled) {
            for id in ids {
                if let original = message(withID: id), original.senderID == currentUserID,
                   let text = V4RecallNotice.reeditableText(original) {
                    drafts[id] = text
                }
            }
        }
        do {
            for batch in ids.chunked(into: MessagingGapsAPIClient.batchLimit) {
                let result = try await messagingGapsAPI.recallMessages(roomID: room, messageIDs: batch, token: token)
                recalled += result.recalledIDs
                skipped += result.skipped
            }
        } catch {
            errorMessage = RedCodeUserText.message(for: error)
            throw error
        }
        guard roomID == room else { return MessageRecallBatchResult(roomID: room, recalledIDs: recalled, skipped: skipped) }
        for id in recalled {
            if let text = drafts[id] { recalledDrafts[id] = text }
            let isOwn = message(withID: id)?.senderID == currentUserID
            try applyMessageUpdate(messageID: id, isDeleted: true, recalledByAdmin: !isOwn, reason: isOwn ? .recalled : .recalledByAdmin, deletedBy: currentUserID)
        }
        return MessageRecallBatchResult(roomID: room, recalledIDs: recalled, skipped: skipped)
    }

    /// WebSocket `message_update`（撤回）：按删除原因与权益决定保留原文还是只显示占位。
    public func applyRecall(_ info: MessageRecallInfo) throws {
        guard info.roomID == roomID else { return }
        try applyMessageUpdate(
            messageID: info.messageID,
            isDeleted: true,
            recalledByAdmin: info.isAdminRecall,
            reason: info.deletedReason ?? (info.isAdminRecall ? .recalledByAdmin : .recalled),
            deletedBy: info.deletedBy
        )
    }

    /// WebSocket `room_history_cleared`（019 字段）：`retained` 时保留本地历史只插入提示，否则照旧清空。
    public func applyHistoryCleared(_ info: RoomHistoryClearedInfo) throws {
        guard info.retained, info.roomID == roomID || roomID.isEmpty else {
            try applyHistoryCleared(roomID: info.roomID)
            return
        }
        guard info.roomID == roomID else { return }
        let reason = info.deletedReason ?? .historyCleared
        if reason == .deletedForBoth || reason == .historyCleared {
            // 对方删除聊天并同时为我删除（4）/ 对方清空私聊（3）：之前的消息标为“对方已删除 / 已清空聊天记录”，
            // 开通权益时保留原文；权益收窄时与撤回一样擦除（T044 S1）。
            let cutoff = info.clearedAt ?? Date()
            let retain = retentionPolicy.retains(reason)
            let transform: (ChatMessage) -> ChatMessage = { message in
                guard !message.isDeleted, !message.id.hasPrefix("local-"), message.timestamp <= cutoff,
                      message.messageType != .system else { return message }
                return message.replacingDeleted(reason: reason, deletedBy: info.clearedBy, retainOriginal: retain)
            }
            messages = messages.map(transform)
            mapContext(transform)
            if !olderMessages.isEmpty { olderMessages = olderMessages.map(transform) }
            pinnedMessages = []
        }
        let kind: RoomPeerEvents.Kind = reason == .deletedForBoth ? .chatDeleted : .historyCleared
        peerEvents = RoomPeerEvents(
            roomID: roomID,
            events: peerEvents.events + [RoomPeerEvents.Event(kind: kind, at: info.clearedAt ?? Date())],
            removedByPeer: peerEvents.removedByPeer
        )
        try persist()
    }

    /// 读取私聊对方的操作（需 `chat.peer_history_view`；未开通不调用）。失败保持上次结果。
    public func refreshPeerEvents(token: String, isPrivateChat: Bool) async {
        let room = roomID
        guard !room.isEmpty, isPrivateChat, retentionPolicy.peerHistoryView, let messagingGapsAPI else {
            if !retentionPolicy.peerHistoryView { peerEvents = .empty }
            return
        }
        do {
            let events = try await messagingGapsAPI.fetchPeerEvents(roomID: room, token: token)
            guard roomID == room else { return }
            peerEvents = events
        } catch {
            // 未开通（403）或旧服务端：不显示对方操作提示。
            if roomID == room, (error as? NetworkFailure)?.kind == .forbidden { peerEvents = .empty }
        }
    }

    /// 发送被服务端以 40306（对方已注销）拒绝：切到禁用态并通知应用层。
    func notePeerAccountDeleted(_ error: Error) {
        guard (error as? NetworkFailure)?.isPeerAccountDeleted == true, !roomID.isEmpty else { return }
        peerAccountDeletedBySend = true
        onPeerAccountDeleted?(roomID)
    }

    // MARK: 离线对账（019 T044）

    /// 按会话可见起点（`/chats` 的 `history_cleared_at` / `chat_deleted_at`）截断当前页与缓存。
    public func applyHistoryCutoff(_ cutoff: Date) throws {
        guard !roomID.isEmpty else { return }
        let keep: (ChatMessage) -> Bool = { !ChatHistoryReconciler.isReconcilable($0) || $0.timestamp > cutoff }
        let before = messages.count + olderMessages.count + (contextMessages?.count ?? 0)
        messages = messages.filter(keep)
        if !olderMessages.isEmpty { olderMessages = olderMessages.filter(keep) }
        if contextMessages != nil { contextMessages = contextMessages?.filter(keep) }
        pinnedMessages = pinnedMessages.filter(keep)
        if let quotedMessage, !keep(quotedMessage) { self.quotedMessage = nil }
        guard before != messages.count + olderMessages.count + (contextMessages?.count ?? 0) else { return }
        try persist()
    }

    /// 服务端是否保存消息（relay_only 时服务端没有历史，不能拿空结果对账）；读不到运行模式时按不确定处理，不对账。
    private func serverStoresMessages() async -> Bool {
        if let cached = cachedServerStoresMessages, Date().timeIntervalSince(cached.at) < 300 { return cached.value }
        guard let messageRuntime else { return true }
        guard let runtime = try? await messageRuntime() else { return false }
        let value = !runtime.isRelayOnly
        cachedServerStoresMessages = (value, Date())
        return value
    }

    /// 以服务端最新窗口为准删除窗口时间范围内本地多余的行（离线期间被撤回、隐藏、为对方删除的消息不在返回里）。
    /// 调用方随后 `persist()`。
    func reconcileLatestWindow(remote: [ChatMessage], limit: Int) async {
        let room = roomID
        let stale = ChatHistoryReconciler.staleIDs(local: messages, remote: remote, pageLimit: limit)
        guard !stale.isEmpty, await serverStoresMessages(), roomID == room else { return }
        removeLocally(stale)
        historySyncStats.reconciledRemovals += stale.count
        AppLog.info("chat", "reconcile room=\(LogFormat.id(room)) removed=\(stale.count)")
    }

    private func removeLocally(_ ids: Set<String>) {
        messages.removeAll { ids.contains($0.id) }
        if contextMessages != nil { contextMessages?.removeAll { ids.contains($0.id) } }
        if olderMessages.contains(where: { ids.contains($0.id) }) { olderMessages.removeAll { ids.contains($0.id) } }
        pinnedMessages.removeAll { ids.contains($0.id) }
        if let quotedMessage, ids.contains(quotedMessage.id) { self.quotedMessage = nil }
    }
}

extension Array {
    func chunked(into size: Int) -> [[Element]] {
        guard size > 0, !isEmpty else { return isEmpty ? [] : [self] }
        return stride(from: 0, to: count, by: size).map { Array(self[$0..<Swift.min($0 + size, count)]) }
    }
}

/// 列表滚动定位请求；`nonce` 保证每次点击都会触发（即使目标相同）。
public struct ChatJumpRequest: Equatable, Sendable {
    public let messageID: String
    public let nonce: Int
}

public enum ChatJumpOutcome: Equatable, Sendable {
    /// 目标已在列表中，直接滚动。
    case scrolled(String)
    /// 拉取了上下文后定位。
    case loadedContext(String)
    /// 目标已删除或不可见。
    case unavailable
    case failed
}

extension ChatMessage {
    func replacingID(_ id: String, status: ChatMessageStatus) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: attachments,
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    func replacingParts(_ parts: [ChatMessagePart]) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: parts.filter(\.isSupported).compactMap(\.attachment),
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    /// 从本地缓存还原。`messageType` 存的是服务端原始字符串；当前版本仍不认识的类型/分片，
    /// 若存有服务端原始 JSON，就用当前版本重新解码其类型与分片（升级后可重新渲染，FR-051）。
    /// 从本地消息缓存还原（公开：E2EE / relay_only 下举报从本地取最近消息等场景使用）。
    public init(cacheDraft draft: RedCodeMessageDraft) {
        let rawPayload = draft.serverPayloadJSON.flatMap(ChatMessageRawPayload.init(jsonString:))
        let cachedType = ChatMessageType(rawValue: draft.messageType)
        var parts = draft.cachedExtras.parts
        var messageType = cachedType
        if !cachedType.isKnown || parts.contains(where: { !$0.isSupported }),
           let rawPayload,
           let redecoded = ChatMessage.redecoded(from: rawPayload),
           redecoded.id == draft.id {
            messageType = redecoded.messageType
            parts = redecoded.parts
        }
        self.init(
            id: draft.id,
            roomID: draft.roomID,
            senderID: draft.senderID,
            senderName: draft.senderName ?? draft.senderID,
            content: draft.content,
            messageType: messageType,
            status: ChatMessageStatus(rawValue: draft.status) ?? .sent,
            timestamp: draft.timestamp,
            isDeleted: draft.isDeleted,
            recalledByAdmin: draft.isDeleted && draft.cachedExtras.recalledByAdmin,
            isPinned: draft.isPinned,
            quotedMessage: ChatMessage.restoredQuote(draft: draft, rawPayload: rawPayload),
            parts: parts,
            attachments: parts.filter(\.isSupported).compactMap(\.attachment),
            reactions: draft.cachedExtras.reactions,
            isEdited: draft.isEdited,
            editedAt: draft.editedAt,
            meta: draft.cachedExtras.meta ?? ChatMessageMeta(),
            rawPayload: rawPayload,
            roomSeq: draft.roomSeq,
            originalText: draft.originalText
        )
    }

    /// 还原引用：优先用随缓存落盘的完整引用；旧缓存只有 id 时，用服务端原始 JSON 里的引用补全；
    /// 都没有才退回只带 id 的空壳（之后由 `hydratingShellQuotes` 用本地被引用消息补全）。
    static func restoredQuote(draft: RedCodeMessageDraft, rawPayload: ChatMessageRawPayload?) -> ChatMessageQuote? {
        guard let quoteID = draft.quotedMessageID else { return nil }
        if let cached = draft.cachedExtras.quote?.asQuote, cached.id == quoteID { return cached }
        if let rawPayload,
           let quote = ChatMessage.redecoded(from: rawPayload)?.quotedMessage,
           quote.id == quoteID, !quote.isShell {
            return quote
        }
        return ChatMessageQuote(id: quoteID, roomID: draft.roomID, senderID: "", senderName: "", content: "")
    }

    static func pendingText(
        roomID: String,
        senderID: String,
        senderName: String,
        content: String,
        quotedMessage: ChatMessageQuote?,
        originalText: String? = nil
    ) -> ChatMessage {
        ChatMessage(
            id: "local-\(Date().timeIntervalSince1970)-\(UUID().uuidString)",
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: .text,
            status: .sending,
            timestamp: Date(),
            quotedMessage: quotedMessage,
            originalText: originalText
        )
    }

    static func pendingMedia(
        localID: String,
        roomID: String,
        senderID: String,
        senderName: String,
        caption: String?,
        files: [PreparedUploadFile],
        quotedMessage: ChatMessageQuote?,
        sticker: ChatStickerRef? = nil,
        originalText: String? = nil
    ) -> ChatMessage {
        let parts = files.enumerated().map { index, file in
            ChatMessagePart(
                position: index,
                partType: file.chatMessageType,
                attachment: ChatMessageAttachment(
                    key: file.localURL.absoluteString,
                    name: file.fileName,
                    mimeType: file.contentType,
                    size: file.size,
                    width: file.width,
                    height: file.height,
                    durationMilliseconds: file.durationMilliseconds
                ),
                extra: sticker.flatMap { file.kind == .image ? ChatMessagePart.Extra(pollID: nil, sticker: $0) : nil }
            )
        }
        let content = caption?.nilIfEmpty ?? (sticker != nil ? RedCodeUserText.stickerPlaceholder : files.summaryText)
        return ChatMessage(
            id: localID,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: files.messageType(caption: caption),
            status: .sending,
            timestamp: Date(),
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: parts.compactMap(\.attachment),
            originalText: originalText
        )
    }

    /// 写入本地消息缓存的形状。
    public var cacheDraft: RedCodeMessageDraft {
        RedCodeMessageDraft(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType.rawValue,
            status: (status ?? .sent).rawValue,
            timestamp: timestamp,
            isDeleted: isDeleted,
            isPinned: isPinned,
            quotedMessageID: quotedMessage?.id,
            rawPayloadJSON: cacheExtrasJSON,
            isEdited: isEdited,
            editedAt: editedAt,
            serverPayloadJSON: rawPayload?.jsonString,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    /// 输入框上方“回复”条的文字：与气泡引用条同一口径（有说明文字时不带“[图片]”等占位）。
    var replyPreviewText: String { asQuote.previewText }

    var asQuote: ChatMessageQuote {
        ChatMessageQuote(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            timestamp: timestamp,
            isDeleted: isDeleted,
            parts: parts
        )
    }

    func replacingQuote(_ quote: ChatMessageQuote?) -> ChatMessage {
        ChatMessage(
            id: id, roomID: roomID, senderID: senderID, senderName: senderName, content: content,
            encryptedContent: encryptedContent, encryptionMetadata: encryptionMetadata,
            messageType: messageType, status: status, timestamp: timestamp, isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin, isPinned: isPinned, pinnedAt: pinnedAt, pinnedBy: pinnedBy,
            quotedMessage: quote, parts: parts, attachments: attachments, reactions: reactions,
            isEdited: isEdited, editedAt: editedAt, meta: meta, rawPayload: rawPayload,
            roomSeq: roomSeq, originalText: originalText
        )
    }

    func replacingStatus(_ status: ChatMessageStatus) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: attachments,
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    func replacingReactions(_ reactions: [MessageReactionSummary]) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: attachments,
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    /// 标记为已删除/撤回；`recalledByAdmin` 为 true 表示由群主/管理员撤回他人消息（显示居中占位）。
    /// 019：`reason` 记录删除原因；`retainOriginal` 为 true（开通权益且原因可保留）时保留原文，否则正文、分片与原始 JSON 一并擦除。
    func replacingDeleted(
        recalledByAdmin recalledByAdminFlag: Bool = false,
        reason: ChatMessageDeletedReason? = nil,
        deletedBy: String? = nil,
        retainOriginal: Bool = false
    ) -> ChatMessage {
        let byAdmin = recalledByAdminFlag || recalledByAdmin || reason == .recalledByAdmin
        let keep = retainOriginal && !byAdmin
        var nextMeta = meta
        nextMeta.deletedReason = reason ?? meta.deletedReason ?? (byAdmin ? .recalledByAdmin : nil)
        nextMeta.deletedBy = deletedBy ?? meta.deletedBy
        return ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: keep ? content : "",
            messageType: messageType,
            status: .deleted,
            timestamp: timestamp,
            isDeleted: true,
            recalledByAdmin: byAdmin,
            isPinned: false,
            quotedMessage: quotedMessage,
            parts: keep ? parts : [],
            attachments: keep ? attachments : [],
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: nextMeta,
            rawPayload: keep ? rawPayload : nil,
            roomSeq: roomSeq,
            originalText: nil
        )
    }

    /// 被引用的消息已删除（撤回、为对方删除等）：引用块改为占位，不再带原文（与服务端口径一致）。
    func replacingQuoteDeleted(ids: Set<String>) -> ChatMessage {
        guard let quote = quotedMessage, ids.contains(quote.id), !quote.isDeleted || !quote.content.isEmpty || !quote.parts.isEmpty else {
            return self
        }
        return ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            encryptedContent: encryptedContent,
            encryptionMetadata: encryptionMetadata,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quote.deletedPlaceholder,
            parts: parts,
            attachments: attachments,
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload.map(Self.scrubbingQuote),
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    /// 原始 JSON 里的 `quoted_message` 同样去掉原文（以后按原始 JSON 重新渲染时也只得到占位）。
    static func scrubbingQuote(_ payload: ChatMessageRawPayload) -> ChatMessageRawPayload {
        guard case .object(var object) = payload.json, case .object(var quote)? = object["quoted_message"] else { return payload }
        quote["content"] = .string("")
        quote["parts"] = .array([])
        quote["is_deleted"] = .bool(true)
        object["quoted_message"] = .object(quote)
        return ChatMessageRawPayload(json: .object(object))
    }

    /// 编辑事件：新正文同时写入内容和首个纯文本分片（气泡按分片/内容渲染），并标记已编辑。
    func replacingEdited(content newContent: String, editedAt newEditedAt: Date?) -> ChatMessage {
        var replaced = false
        let newParts = parts.map { part -> ChatMessagePart in
            guard !replaced, part.partType == .text, part.attachment == nil, part.extra?.pollID == nil else {
                return part
            }
            replaced = true
            return ChatMessagePart(position: part.position, partType: .text, text: newContent, attachment: nil, extra: part.extra)
        }
        return ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: newContent,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: isPinned,
            pinnedAt: pinnedAt,
            pinnedBy: pinnedBy,
            quotedMessage: quotedMessage,
            parts: newParts,
            attachments: attachments,
            reactions: reactions,
            isEdited: true,
            editedAt: newEditedAt ?? editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            // 正文没变的编辑回推（本机刚保存的编辑回声）保留原文；正文变了而 WS 帧不带原文时，旧原文已过期，清掉。
            originalText: newContent == content ? originalText : nil
        )
    }

    func replacingPinned(_ pinned: Bool) -> ChatMessage {
        replacingPinned(
            pinned,
            pinnedAt: pinned ? Date() : nil,
            pinnedBy: pinned ? senderID : nil
        )
    }

    func replacingPinned(_ pinned: Bool, pinnedAt: Date?, pinnedBy: String?) -> ChatMessage {
        ChatMessage(
            id: id,
            roomID: roomID,
            senderID: senderID,
            senderName: senderName,
            content: content,
            messageType: messageType,
            status: status,
            timestamp: timestamp,
            isDeleted: isDeleted,
            recalledByAdmin: recalledByAdmin,
            isPinned: pinned,
            pinnedAt: pinned ? pinnedAt : nil,
            pinnedBy: pinned ? pinnedBy : nil,
            quotedMessage: quotedMessage,
            parts: parts,
            attachments: attachments,
            reactions: reactions,
            isEdited: isEdited,
            editedAt: editedAt,
            meta: meta,
            rawPayload: rawPayload,
            roomSeq: roomSeq,
            originalText: originalText
        )
    }

    func merged(with incoming: ChatMessage) -> ChatMessage {
        // 024：服务端带了 @ 信息或这次是编辑（正文重算）时以服务端为准；否则（旧服务端 / 漏带字段的入口）保留本地已有的。
        let incomingHasMention = !incoming.mentionedUserIDs.isEmpty || incoming.mentionAll
        let editedNow = incoming.isEdited && incoming.editedAt != editedAt
        let mergedMentions = incomingHasMention || editedNow
            ? (ids: incoming.mentionedUserIDs, all: incoming.mentionAll)
            : (ids: mentionedUserIDs, all: mentionAll)
        return ChatMessage(
            id: id,
            roomID: incoming.roomID,
            senderID: incoming.senderID,
            senderName: incoming.senderName,
            content: incoming.content,
            encryptedContent: incoming.encryptedContent ?? encryptedContent,
            encryptionMetadata: incoming.encryptionMetadata ?? encryptionMetadata,
            messageType: incoming.messageType,
            status: Self.mergedStatus(local: status, incoming: incoming.status),
            timestamp: incoming.timestamp,
            isDeleted: incoming.isDeleted,
            recalledByAdmin: incoming.isDeleted ? (incoming.recalledByAdmin || recalledByAdmin) : false,
            isPinned: incoming.isPinned,
            pinnedAt: incoming.pinnedAt ?? pinnedAt,
            pinnedBy: incoming.pinnedBy ?? pinnedBy,
            quotedMessage: Self.mergedQuote(local: quotedMessage, incoming: incoming.quotedMessage),
            // 服务端为已删除时以服务端为准：本地旧分片、附件与原始 JSON 一律丢弃（无权益时服务端不带原文，磁盘上也不能留）。
            parts: incoming.isDeleted || !incoming.parts.isEmpty ? incoming.parts : parts,
            attachments: incoming.isDeleted || !incoming.attachments.isEmpty ? incoming.attachments : attachments,
            reactions: incoming.reactions.isEmpty ? reactions : incoming.reactions,
            isEdited: incoming.isEdited || isEdited,
            editedAt: incoming.editedAt ?? editedAt,
            meta: ChatMessageMeta(
                deletedReason: incoming.isDeleted ? (incoming.deletedReason ?? meta.deletedReason) : nil,
                deletedBy: incoming.isDeleted ? (incoming.meta.deletedBy ?? meta.deletedBy) : nil,
                senderAccountDeleted: incoming.senderAccountDeleted || senderAccountDeleted,
                mentionedUserIDs: mergedMentions.ids,
                mentionAll: mergedMentions.all
            ),
            rawPayload: incoming.isDeleted ? incoming.rawPayload : (incoming.rawPayload ?? rawPayload),
            roomSeq: incoming.roomSeq ?? roomSeq,
            // WS 帧不带 original_text：本地已有的原文不能被 nil 覆盖；历史/HTTP 带来的值以服务端为准；已删除消息不保留原文。
            originalText: incoming.isDeleted ? nil : (incoming.originalText ?? originalText)
        )
    }

    /// 引用合并：空壳（只有 id）不得覆盖同 id 的完整引用；其余以服务端为准。
    static func mergedQuote(local: ChatMessageQuote?, incoming: ChatMessageQuote?) -> ChatMessageQuote? {
        guard let incoming else { return local }
        if incoming.isShell, let local, !local.isShell, local.id == incoming.id { return local }
        return incoming
    }

    /// 已读只升不降：本地已知已读（实时回执推断）时，刷新/补偿拿到的 `sent`/`sending`/缺省不能把它降回单勾。
    /// 撤回、失败等其它状态照旧以服务端为准。
    static func mergedStatus(local: ChatMessageStatus?, incoming: ChatMessageStatus?) -> ChatMessageStatus? {
        if local == .read, incoming == nil || incoming == .sent || incoming == .sending {
            return .read
        }
        return incoming ?? local
    }

    func matchesPending(serverMessage: ChatMessage) -> Bool {
        id.hasPrefix("local-")
            && roomID == serverMessage.roomID
            && senderID == serverMessage.senderID
            && content == serverMessage.content
            && (quotedMessage?.id ?? "") == (serverMessage.quotedMessage?.id ?? "")
    }
}

private struct CachedMessageExtras: Codable {
    let parts: [ChatMessagePart]
    let reactions: [MessageReactionSummary]
    /// 群主/管理员撤回他人消息的标记（缺省 false，旧缓存兼容）。
    let recalledByAdmin: Bool
    /// 019：删除原因、执行者、发送者已注销（缺省 nil，旧缓存兼容）。
    let meta: ChatMessageMeta?
    /// 完整引用快照（缺省 nil，旧缓存兼容）：只存 id 会让重启后的引用条变空壳。
    let quote: CachedQuote?

    static let empty = CachedMessageExtras(parts: [], reactions: [])

    init(
        parts: [ChatMessagePart], reactions: [MessageReactionSummary], recalledByAdmin: Bool = false,
        meta: ChatMessageMeta? = nil, quote: CachedQuote? = nil
    ) {
        self.quote = quote
        self.parts = parts
        self.reactions = reactions
        self.recalledByAdmin = recalledByAdmin
        self.meta = meta
    }

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        parts = container.decodeLossyArrayIfPresent(ChatMessagePart.self, forKey: .parts) ?? []
        reactions = container.decodeLossyArrayIfPresent(MessageReactionSummary.self, forKey: .reactions) ?? []
        recalledByAdmin = try container.decodeIfPresent(Bool.self, forKey: .recalledByAdmin) ?? false
        meta = (try? container.decodeIfPresent(ChatMessageMeta.self, forKey: .meta)) ?? nil
        quote = (try? container.decodeIfPresent(CachedQuote.self, forKey: .quote)) ?? nil
    }
}

/// `ChatMessageQuote` 的本地缓存形状（引用本身只实现了 Decodable，且字段名对应服务端 JSON）。
private struct CachedQuote: Codable {
    let id: String
    let roomID: String
    let senderID: String
    let senderName: String
    let content: String
    let messageType: String
    let timestamp: Date?
    let isDeleted: Bool
    let parts: [ChatMessagePart]

    init(_ quote: ChatMessageQuote) {
        id = quote.id
        roomID = quote.roomID
        senderID = quote.senderID
        senderName = quote.senderName
        content = quote.content
        messageType = quote.messageType.rawValue
        timestamp = quote.timestamp
        isDeleted = quote.isDeleted
        parts = quote.parts
    }

    var asQuote: ChatMessageQuote {
        ChatMessageQuote(
            id: id, roomID: roomID, senderID: senderID, senderName: senderName, content: content,
            messageType: ChatMessageType(rawValue: messageType), timestamp: timestamp, isDeleted: isDeleted, parts: parts
        )
    }
}

extension ChatMessageQuote {
    /// 只有 id 的空壳引用（缓存还原的兜底）：不能覆盖完整引用，也不应写回缓存。
    var isShell: Bool {
        !isDeleted && senderName.isEmpty && content.isEmpty && parts.isEmpty
    }
}

extension Array where Element == ChatMessage {
    /// 引用仍是空壳的消息，用同一批里被引用的那条消息补全（旧缓存只存了 id 的情形）。
    func hydratingShellQuotes() -> [ChatMessage] {
        guard contains(where: { $0.quotedMessage?.isShell == true }) else { return self }
        let byID = Dictionary(self.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        return map { message in
            guard let quote = message.quotedMessage, quote.isShell, let source = byID[quote.id] else { return message }
            return message.replacingQuote(source.asQuote)
        }
    }
}

private struct PendingThumbnailUpload {
    let key: String
    let bytes: Data
    let metadata: MediaUploadMetadata
}

/// 取消意图：用户主动取消（abort 服务端分片会话）与被动中断（离开会话/后台回收，保留会话供续传）。
final class UploadCancelIntent: @unchecked Sendable {
    private let lock = NSLock()
    private var abort = false
    var abortSession: Bool {
        get { lock.lock(); defer { lock.unlock() }; return abort }
        set { lock.lock(); abort = newValue; lock.unlock() }
    }
}

private struct MediaUploadIntent {
    let files: [PreparedUploadFile]
    let caption: String?
    var captionOriginal: String? = nil
    var sticker: ChatStickerRef? = nil
    var encryptionRequired: Bool?
    var sendAttempted = false
    var thumbnails: [Int: String] = [:]
    var pendingThumbnails: [Int: PendingThumbnailUpload] = [:]
    var completed: [Int: UploadedMediaFile] = [:]
    var encrypted: [Int: E2eeAttachmentPart] = [:]
}

private struct UploadedMediaFile: Sendable {
    let file: PreparedUploadFile
    let objectKey: String
    let thumbnailKey: String?
}

private struct AttachmentUploadBatch: Sendable {
    let uploaded: [UploadedMediaFile]
    let encryptedParts: [E2eeAttachmentPart]
}

private extension PreparedUploadFile {
    var uploadMetadata: MediaUploadMetadata {
        MediaUploadMetadata(
            fileName: fileName,
            contentType: contentType,
            fileSize: size,
            hashValue: hashValue,
            hashAlgorithm: hashAlgorithm
        )
    }

    var mediaPartType: MediaPartType {
        switch kind {
        case .image:
            .image
        case .video:
            .video
        case .audio:
            .audio
        case .file:
            .file
        }
    }

    var chatMessageType: ChatMessageType {
        switch kind {
        case .image:
            .image
        case .video:
            .video
        case .audio:
            .audio
        case .file:
            .file
        }
    }
}

private extension Array where Element == UploadedMediaFile {
    func chatParts(sticker: ChatStickerRef?) -> [ChatMessagePart] {
        guard let sticker else { return chatParts }
        return chatParts.map { part in
            guard part.partType == .image else { return part }
            return ChatMessagePart(
                position: part.position, partType: part.partType, text: part.text, attachment: part.attachment,
                extra: ChatMessagePart.Extra(pollID: part.extra?.pollID, sticker: sticker)
            )
        }
    }

    func outgoingParts(caption: String?, sticker: ChatStickerRef?) -> [OutgoingMessagePart] {
        outgoingParts(caption: caption).map { part in
            guard let sticker, part.type == .image else { return part }
            var copy = part
            copy.sticker = sticker
            return copy
        }
    }

    var chatParts: [ChatMessagePart] {
        enumerated().map { index, item in
            ChatMessagePart(
                position: index,
                partType: item.file.chatMessageType,
                attachment: ChatMessageAttachment(
                    key: item.objectKey,
                    name: item.file.fileName,
                    mimeType: item.file.contentType,
                    size: item.file.size,
                    width: item.file.width,
                    height: item.file.height,
                    durationMilliseconds: item.file.durationMilliseconds,
                    thumbnailKey: item.thumbnailKey
                )
            )
        }
    }

    func outgoingParts(caption: String?) -> [OutgoingMessagePart] {
        var parts: [OutgoingMessagePart] = []
        if let caption = caption?.nilIfEmpty {
            parts.append(.text(caption))
        }
        for item in self {
            parts.append(
                .attachment(
                    type: item.file.chatMessageType,
                    key: item.objectKey,
                    name: item.file.fileName,
                    mime: item.file.contentType,
                    size: item.file.size,
                    width: item.file.width,
                    height: item.file.height,
                    durationMilliseconds: item.file.durationMilliseconds,
                    thumbnailKey: item.thumbnailKey
                )
            )
        }
        return parts
    }
}

private extension Array where Element == PreparedUploadFile {
    var summaryText: String {
        map { file in
            switch file.kind {
            case .image:
                "[图片]"
            case .video:
                "[视频]"
            case .audio:
                "[语音]"
            case .file:
                "[文件]"
            }
        }
        .joined(separator: " ")
    }

    func messageType(caption: String?) -> ChatMessageType {
        if count == 1, caption?.nilIfEmpty == nil {
            return first?.chatMessageType ?? .file
        }
        return .mixed
    }
}

extension ChatMessage {
    /// 重发附件消息时要带的说明文字。没有说明文字的附件消息，本地回显用“[图片]”这类占位摘要充当 `content`，
    /// 它不是用户输入；重发时若原样当文字发出，服务端会补一个文字部件，收件人就会在图片下看到中文“[图片]”。
    var resendCaption: String? {
        let trimmed = content.trimmingCharacters(in: .whitespacesAndNewlines)
        if trimmed.isEmpty || V4MessageText.isPlaceholderSummary(trimmed) { return nil }
        return trimmed
    }
}

private extension ChatMessage {
    func outgoingPartsForResend() -> [OutgoingMessagePart] {
        var outgoing: [OutgoingMessagePart] = []
        for part in parts {
            if part.partType == .text, let text = part.text?.nilIfEmpty {
                outgoing.append(.text(text))
                continue
            }
            guard let attachment = part.attachment else {
                continue
            }
            var item = OutgoingMessagePart.attachment(
                type: part.partType,
                key: attachment.key,
                name: attachment.name,
                mime: attachment.mimeType,
                size: attachment.size,
                width: attachment.width,
                height: attachment.height,
                durationMilliseconds: attachment.durationMilliseconds,
                thumbnailKey: attachment.thumbnailKey
            )
            if part.partType == .image { item.sticker = part.extra?.sticker }
            outgoing.append(item)
        }
        return outgoing
    }
}

private extension RedCodeMessageDraft {
    var cachedExtras: CachedMessageExtras {
        guard let rawPayloadJSON,
              let data = rawPayloadJSON.data(using: .utf8),
              let extras = try? JSONDecoder().decode(CachedMessageExtras.self, from: data) else {
            return .empty
        }
        return extras
    }
}

private extension ChatMessage {
    var cacheExtrasJSON: String? {
        let hasMeta = meta != ChatMessageMeta()
        let extras = CachedMessageExtras(
            parts: parts,
            reactions: reactions,
            recalledByAdmin: isDeleted && recalledByAdmin,
            meta: hasMeta ? meta : nil,
            quote: quotedMessage.flatMap { $0.isShell ? nil : CachedQuote($0) }
        )
        guard !extras.parts.isEmpty || !extras.reactions.isEmpty || extras.recalledByAdmin || hasMeta || extras.quote != nil,
              let data = try? JSONEncoder().encode(extras) else {
            return nil
        }
        return String(data: data, encoding: .utf8)
    }
}

private extension Array where Element == ChatMessage {
    /// 房间内显示顺序：有 `room_seq` 的按序号、其余按时间（017 D6；名字沿用，调用点不变）。
    func sortedByTimestamp() -> [ChatMessage] {
        roomOrdered()
    }
}

private extension Array where Element == MessageReactionSummary {
    func visibleReactions() -> [MessageReactionSummary] {
        filter { !$0.reactionKey.isEmpty && $0.count > 0 }
            .sorted { lhs, rhs in
                if lhs.hasSelf != rhs.hasSelf {
                    return lhs.hasSelf && !rhs.hasSelf
                }
                if lhs.count != rhs.count {
                    return lhs.count > rhs.count
                }
                return lhs.reactionKey < rhs.reactionKey
            }
    }
}

private extension String {
    var nilIfEmpty: String? {
        let trimmed = trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }
}

// MARK: - 017 房间序号：缺口检测、按序号追平、积压与上滑补回

/// 一次按序号追平的结果。
public enum RoomSeqSyncResult: Equatable, Sendable {
    /// 没有可用的序号同步（旧服务端、没有序号、房间未建立状态）：调用方走旧逻辑。
    case unavailable
    /// 已有一次追平在进行，本次并入（结束后会再补一次）。
    case coalesced
    /// 追平完成；`applied` 为并入的消息条数。
    case synced(applied: Int)
    /// 积压超过阈值（或页数超限）：已改为只加载最新一页，并记录缺口边界。
    case backlog
    /// 请求失败（已按退避排好重试）。
    case failed
}

extension ChatDetailController {
    /// 最新一页拉到之后建立 / 推进序号状态。返回是否由序号逻辑接管了追平（true 时不再走 since_id）。
    func alignSequenceAfterLatestPage(remote: [ChatMessage], token: String) async -> Bool {
        let room = roomID
        guard !seqSyncUnsupported, let top = remote.compactMap(\.roomSeq).max() else { return false }
        if seqBook.state(roomID: room) == nil {
            // 首次打开（D4 步骤 0）：以这页最大序号为连续已同步序号，页底之前走 before_id 上滑。
            seqBook.seed(roomID: room, syncedSeq: top)
            return true
        }
        let result = await syncBySeq(token: token, reason: "enter")
        if seqBook.state(roomID: room)?.hasGap == true { setOlderStateMoreForGap() }
        return result != .unavailable
    }

    /// 按序号追平当前房间：`sync(after_seq = synced_seq)` 逐页拉到 `has_more == false`，
    /// 同一时刻只有一次在途（单飞）；积压超过阈值改为最新一页 + 缺口边界；失败按 1/2/5/10 s 退避。
    @discardableResult
    public func syncBySeq(token: String, reason: String = "catch-up") async -> RoomSeqSyncResult {
        latestToken = token
        let room = roomID
        let account = currentUserID
        guard !room.isEmpty, !seqSyncUnsupported, seqBook.state(roomID: room) != nil else { return .unavailable }
        if isSeqSyncing {
            seqSyncPending = true
            return .coalesced
        }
        isSeqSyncing = true
        let generation = seqGeneration
        var result: RoomSeqSyncResult = .synced(applied: 0)
        var pages = 0
        var applied = 0
        sync: while true {
            guard let synced = seqBook.syncedSeq(roomID: room) else {
                result = .unavailable
                break
            }
            let page: ChatMessageSyncPage
            do {
                page = try await api.syncMessages(
                    roomID: room, afterSeq: synced, limit: RoomSeqSyncPolicy.syncPageSize, token: token
                )
            } catch let failure as NetworkFailure where failure.kind == .notFound && failure.serverCode == nil {
                // 旧服务端没有该接口：本次进程内回退旧逻辑。
                guard generation == seqGeneration else { result = .failed; break }
                AppLog.info("chat", "messages/sync unavailable, fall back to legacy room=\(LogFormat.id(room))")
                seqSyncUnsupported = true
                result = .unavailable
                break
            } catch {
                AppLog.warn("chat", "seq sync failed room=\(LogFormat.id(room))", error: error)
                guard generation == seqGeneration else { result = .failed; break }
                if roomID == room, let delay = seqBook.recordFailure(roomID: room) { scheduleSeqRetry(after: delay, room: room) }
                result = .failed
                break
            }
            guard roomID == room, currentUserID == account, generation == seqGeneration, seqBook.state(roomID: room) != nil else {
                result = .failed
                break
            }
            pages += 1
            if page.droppedCount > 0 {
                AppLog.warn("chat", "seq sync dropped \(page.droppedCount) undecodable message(s) room=\(LogFormat.id(room))")
            }
            let backlog = page.latestSeq - synced > RoomSeqSyncPolicy.backlogThreshold
            if backlog || page.throughSeq < synced || (page.hasMore && pages >= RoomSeqSyncPolicy.maxPages) {
                // 积压（D4 步骤 4）、服务端序号回退（库被重置）或页数超限：不逐页追平。
                do {
                    try await loadLatestPageAfterBacklog(
                        room: room, account: account, token: token, oldSynced: synced, latestSeq: page.latestSeq, generation: generation
                    )
                    guard generation == seqGeneration else { result = .failed; break sync }
                    seqBook.recordSuccess(roomID: room)
                    result = .backlog
                } catch {
                    AppLog.warn("chat", "seq backlog reload failed room=\(LogFormat.id(room))", error: error)
                    guard generation == seqGeneration else { result = .failed; break sync }
                    if let delay = seqBook.recordFailure(roomID: room) { scheduleSeqRetry(after: delay, room: room) }
                    result = .failed
                }
                break sync
            }
            var transientDegraded: [Int64] = []
            // 本页的失败位置：有丢弃消息时是“只能安全推进到”的序号；解析失败与解码丢弃共用同一个位置与同一次计数。
            let dropSafe = page.droppedCount > 0 ? max((page.droppedMinSeq ?? synced + 1) - 1, synced) : synced
            var countedAttempts: Int?
            func pageAttempts() -> Int {
                if let countedAttempts { return countedAttempts }
                let value = seqBook.recordDroppedAttempt(roomID: room, anchor: dropSafe, now: seqNow())
                countedAttempts = value
                seqLastPageAttempts = value
                return value
            }
            do {
                var resolved: [ChatMessage] = []
                // 瞬时失败（会话未就绪、协议状态缺失等 E2EE 类错误）按位置计数，每页只计一次；网络/传输类错误只退避、不计数。
                // 次数用尽且同一位置首次失败已持续 degradeAfter（60 秒）后，才把这几条降级为未解密占位并记缺口，
                // 否则会话抖动几十秒、或进房/重连/实时帧连续触发就会造成永久降级。
                for message in page.messages.roomOrdered() {
                    let cached = self.message(withID: message.id)
                    do {
                        resolved.append(try await resolveDegrading(message, account: account, token: token, cachedMessage: cached))
                    } catch {
                        guard generation == seqGeneration else { throw error }
                        guard Self.countsTowardDegrade(error) else { throw error }
                        let attempts = pageAttempts()
                        let age = seqBook.droppedAttemptAge(roomID: room, now: seqNow())
                        guard attempts > RoomSeqSyncPolicy.maxAutomaticRetries, age >= RoomSeqSyncPolicy.degradeAfter else { throw error }
                        AppLog.warn("chat", "seq sync resolve gave up msg=\(LogFormat.id(message.id))", error: error)
                        resolved.append(Self.undecryptedPlaceholder(message, cached: cached))
                        transientDegraded.append(message.roomSeq ?? page.throughSeq)
                    }
                }
                guard roomID == room, currentUserID == account, generation == seqGeneration, seqBook.state(roomID: room) != nil else {
                    result = .failed
                    break sync
                }
                if !resolved.isEmpty {
                    let before = Set(messages.map(\.id))
                    messages = Self.mergeMessages(current: messages, incoming: resolved)
                    let touched = Set(resolved.map(\.id))
                    // 被服务端消息替换掉的本地待发行（local-…）同步从库里删除，否则进程被杀重启后会重复显示；
                    // 写入与删除在同一事务里，不会出现只写了一半。
                    let after = Set(messages.map(\.id))
                    let replaced = before.subtracting(after).filter { $0.hasPrefix("local-") }
                    try messageCacheStore.upsertAndDeleteMessages(
                        roomID: room,
                        upserts: messages.filter { touched.contains($0.id) }.map(\.cacheDraft),
                        deletingIDs: Array(replaced)
                    )
                    applied += resolved.count
                }
            } catch {
                AppLog.warn("chat", "seq sync merge failed room=\(LogFormat.id(room))", error: error)
                // 被取消（清缓存、切房间）的旧补拉不能污染新一代的失败计数与退避。
                guard generation == seqGeneration else { result = .failed; break }
                // 退避用尽后，E2EE 类瞬时失败仍每 10 秒自动重试，直到满足降级条件（见 `degradeAfter`）。
                let delay = seqBook.recordFailure(roomID: room) ?? (Self.countsTowardDegrade(error) ? RoomSeqSyncPolicy.e2eeRetryInterval : nil)
                if let delay { scheduleSeqRetry(after: delay, room: room) }
                result = .failed
                break
            }
            if page.droppedCount > 0 || !transientDegraded.isEmpty {
                // 有消息解码失败被丢弃 / 解析失败被降级：丢弃的只推进到被丢那条之前（序号读不出时一步也不推进），
                // 不能把一条没拿到的消息当成已同步；按退避重试。同一位置连续失败超过上限（4 次自动重试）后改记
                // 缺口边界并越过，否则每次进房、重连、实时帧都会再触发一次注定失败的补拉，房间永久卡死。
                // 两类合并成一次缺口计算：起点取两者较小值，计数只在 `pageAttempts` 累加一次。
                let safe = dropSafe
                if safe > synced { seqBook.advance(roomID: room, throughSeq: safe, latestSeq: page.latestSeq) }
                if page.droppedCount > 0, pageAttempts() <= RoomSeqSyncPolicy.maxAutomaticRetries {
                    if let delay = seqBook.recordFailure(roomID: room) { scheduleSeqRetry(after: delay, room: room) }
                    result = .failed
                    break
                }
                var gapFrom = Int64.max
                var gapTo: Int64 = 0
                if page.droppedCount > 0, page.throughSeq > safe {
                    gapFrom = safe
                    gapTo = page.throughSeq + 1
                }
                if let first = transientDegraded.min(), let last = transientDegraded.max() {
                    gapFrom = min(gapFrom, first - 1)
                    gapTo = max(gapTo, last + 1)
                }
                if gapFrom == Int64.max { gapFrom = safe }
                if gapTo - gapFrom > 1 {
                    AppLog.warn(
                        "chat",
                        "seq sync recording gap room=\(LogFormat.id(room)) from=\(gapFrom + 1) to=\(gapTo - 1) dropped=\(page.droppedCount) degraded=\(transientDegraded.count)"
                    )
                    seqBook.recordBacklog(
                        roomID: room, newSyncedSeq: max(page.throughSeq, synced), gapFrom: gapFrom, gapTo: gapTo, latestSeq: page.latestSeq
                    )
                    setOlderStateMoreForGap()
                } else {
                    seqBook.advance(roomID: room, throughSeq: page.throughSeq, latestSeq: page.latestSeq)
                }
                seqBook.recordSuccess(roomID: room)
                result = .synced(applied: applied)
                if !page.hasMore { break }
                continue
            }
            seqBook.advance(roomID: room, throughSeq: page.throughSeq, latestSeq: page.latestSeq)
            seqBook.recordSuccess(roomID: room)
            result = .synced(applied: applied)
            if !page.hasMore { break }
        }
        // 被取消（切房间、离开、清空）的旧补拉到这里不碰单飞标志：它们已属于新一代。
        let current = generation == seqGeneration
        if current { isSeqSyncing = false }
        historySyncStats.catchUpRuns += 1
        historySyncStats.catchUpPages += pages
        historySyncStats.catchUpApplied += applied
        AppLog.info("chat", "seq sync room=\(LogFormat.id(room)) reason=\(reason) pages=\(pages) applied=\(applied) result=\(result)")
        if current, seqSyncPending {
            seqSyncPending = false
            if roomID == room, currentUserID == account, !seqSyncUnsupported {
                let again = await syncBySeq(token: token, reason: "pending")
                if case .synced = result, case .synced(let more) = again { result = .synced(applied: applied + more) }
            }
        }
        return result
    }

    /// 单条确定无法解密（永久失败：密文/元数据损坏、MLS 解密失败）时降级，不让整页补拉失败、
    /// 连带该房间的连续已同步序号永远停在这条之前（MLS 消息不能重复解密，重试也不会成功）。
    /// - 缓存里已有解密结果：直接沿用缓存，不能被没有明文的原始消息覆盖；
    /// - 否则保留原始消息（密文与加密元数据都在、正文为空，即“未解密”占位）；占位所在区间若被记成缺口，
    ///   用户上滑回填（`resolveGapWhileLoadingOlder`）时会重新解析它，成功就替换并写库，之后缺口才会清除。
    /// 会话状态类（未就绪、被阻断、账号不符）与网络类错误不在这里降级，继续抛出：调用方按位置计数、退避重试，
    /// 超过自动重试上限后才降级为占位并记缺口（见 `syncBySeq`）。
    func resolveDegrading(_ message: ChatMessage, account: String, token: String, cachedMessage: ChatMessage?) async throws -> ChatMessage {
        do {
            return try await incomingResolver.resolve(message, source: .history, accountID: account, token: token, cachedMessage: cachedMessage)
        } catch let failure as E2eeIncomingMessageResolverError where failure.isPermanent {
            AppLog.warn("chat", "seq sync resolve degraded msg=\(LogFormat.id(message.id))", error: failure)
            return Self.undecryptedPlaceholder(message, cached: cachedMessage)
        }
    }

    /// 解析失败是否计入“降级”次数：只有 E2EE 自身的失败；网络/传输类（URLError、NetworkFailure、取消等）只退避。
    static func countsTowardDegrade(_ error: Error) -> Bool {
        guard let failure = error as? E2eeIncomingMessageResolverError else { return false }
        return !failure.isPermanent && !failure.isTransport
    }

    /// 降级结果：缓存里有解密结果就沿用缓存明文，否则保留带密文的未解密原始消息。
    static func undecryptedPlaceholder(_ message: ChatMessage, cached: ChatMessage?) -> ChatMessage {
        if let cached, cached.id == message.id, !cached.isUndecryptedE2ee {
            return message.replacingDecryptedContent(cached.content, parts: cached.parts, messageType: cached.messageType)
        }
        return message
    }

    /// 实时帧 / 发送回执出现跳号：先显示，等乱序窗口（800 ms）后仍有空洞再补拉（同一时刻只排一个等待）。
    public func noteSequenceGap(token: String) {
        latestToken = token
        guard seqGapTask == nil, !roomID.isEmpty else { return }
        let room = roomID
        let generation = seqGeneration
        seqGapTask = Task { @MainActor [weak self] in
            guard let self else { return }
            await self.seqSleep(RoomSeqSyncPolicy.gapWait)
            guard generation == self.seqGeneration else { return }
            self.seqGapTask = nil
            guard !Task.isCancelled, self.roomID == room, self.seqBook.hasPendingGap(roomID: room) else { return }
            await self.syncBySeq(token: self.latestToken, reason: "gap")
        }
    }

    /// 等待在途的跳号等待与退避重试结束（测试用）。
    public func waitForSequenceWork() async {
        while true {
            if let task = seqGapTask {
                await task.value
                if seqGapTask == task { seqGapTask = nil }
            } else if let task = seqRetryTask {
                await task.value
                if seqRetryTask == task { seqRetryTask = nil }
            } else {
                break
            }
        }
    }

    func noteSequence(of message: ChatMessage?) {
        guard let message, message.roomID == roomID, let seq = message.roomSeq else { return }
        if seqBook.observeLive(roomID: roomID, seq: seq) == .gap, !latestToken.isEmpty {
            noteSequenceGap(token: latestToken)
        }
    }

    func cancelSeqWork() {
        seqGeneration += 1
        seqUnrecoverablePlaceholders.removeAll()
        seqGapFetchRecord = nil
        seqGapDropBlockedFrom = nil
        seqGapTask?.cancel()
        seqGapTask = nil
        seqRetryTask?.cancel()
        seqRetryTask = nil
        seqRetryWaiting = false
        isSeqSyncing = false
        seqSyncPending = false
    }

    private func scheduleSeqRetry(after delay: TimeInterval, room: String) {
        guard !seqRetryWaiting else { return }
        seqRetryWaiting = true
        let generation = seqGeneration
        seqRetryTask = Task { @MainActor [weak self] in
            guard let self else { return }
            await self.seqSleep(delay)
            guard generation == self.seqGeneration else { return }
            self.seqRetryWaiting = false
            guard !Task.isCancelled, self.roomID == room else { return }
            await self.syncBySeq(token: self.latestToken, reason: "retry")
        }
    }

    /// 积压：只保留最新一页（保留本地待发 / 失败消息），记录缺口边界；更早的靠上滑按需补回。
    private func loadLatestPageAfterBacklog(
        room: String, account: String, token: String, oldSynced: Int64, latestSeq: Int64, generation: Int
    ) async throws {
        let limit = ChatHistorySync.pageSize
        let latest = try await api.loadMessages(roomID: room, token: token, limit: limit, beforeID: nil, sinceID: nil)
        guard roomID == room, currentUserID == account, generation == seqGeneration else { return }
        var resolved: [ChatMessage] = []
        for message in latest {
            resolved.append(try await resolveDegrading(
                message, account: account, token: token, cachedMessage: self.message(withID: message.id)
            ))
        }
        guard roomID == room, currentUserID == account, generation == seqGeneration, seqBook.state(roomID: room) != nil else { return }
        let local = messages.filter { $0.id.hasPrefix("local-") }
        messages = Self.mergeMessages(current: local, incoming: resolved)
        olderMessages = []
        try persist()
        let seqs = resolved.compactMap(\.roomSeq)
        let top = max(seqs.max() ?? 0, 0)
        // 页里没有任何序号（不应出现）时退回以 latest_seq 为准，缺口边界标成整段。
        let newSynced = top > 0 ? top : latestSeq
        seqBook.recordBacklog(
            roomID: room, newSyncedSeq: newSynced, gapFrom: oldSynced, gapTo: seqs.min() ?? newSynced + 1, latestSeq: latestSeq
        )
        setOlderStateMoreForGap()
    }

    func setOlderStateMoreForGap() {
        if olderHistoryState != .more, olderHistoryState != .loading { olderHistoryState = .more }
    }

    /// 上滑一页之后检查缺口：已补回到边界就清除；否则缺口仍在，不得判定“没有更早消息”。
    /// 这一页没有新增（`before_id` 到头但缺口仍在）时按序号 `sync(after_seq = gapFrom)` 直接补缺口。返回缺口是否仍在。
    func resolveGapWhileLoadingOlder(room: String, account: String, token: String, addedByPage: Int) async -> Bool {
        guard let state = seqBook.state(roomID: room), let from = state.gapFromSeq, let to = state.gapToSeq else { return false }
        let generation = seqGeneration
        func current() -> Bool { roomID == room && currentUserID == account && generation == seqGeneration }
        // 先重新解析区间内的未解密占位（降级留下的）：成功就替换并写库。
        await retryPlaceholders(room: room, account: account, token: token, from: from, to: to, generation: generation)
        guard current() else { return true }
        let blocking = unresolvedPlaceholderSeqs(from: from, to: to)
        let dropBlocked = seqGapDropBlockedFrom.map { $0.room == room && $0.from == from } ?? false
        if blocking.isEmpty, !dropBlocked, let minSeq = timelineMessages.compactMap(\.roomSeq).min(), minSeq <= from + 1 {
            seqBook.clearGap(roomID: room)
            return false
        }
        guard addedByPage == 0, !seqSyncUnsupported else { return true }
        if let record = seqGapFetchRecord, record.room == room, record.from == from, record.to == to,
           seqNow().timeIntervalSince(record.at) < Self.seqGapFetchCooldown {
            return true
        }
        seqGapFetchRecord = (room, from, to, seqNow())
        do {
            let page = try await api.syncMessages(roomID: room, afterSeq: from, limit: RoomSeqSyncPolicy.syncPageSize, token: token)
            guard current() else { return true }
            let known = Set(timelineMessages.map(\.id))
            var resolved: [ChatMessage] = []
            for message in page.messages where !known.contains(message.id) && (message.roomSeq ?? 0) < to {
                resolved.append(try await resolveDegrading(message, account: account, token: token, cachedMessage: self.message(withID: message.id)))
            }
            guard current() else { return true }
            if !resolved.isEmpty { olderMessages = (resolved + olderMessages).roomOrdered() }
            // 有消息解码失败被丢弃时只收缩到被丢那条之前（序号读不出则不收缩），不能抹掉仍然丢失的区间；
            // 区间内仍有未解密占位时同样只收缩到最早的占位之前。
            var shrinkTo = page.droppedCount > 0 ? (page.droppedMinSeq.map { $0 - 1 } ?? from) : page.throughSeq
            if let firstBlocking = unresolvedPlaceholderSeqs(from: from, to: to).min() { shrinkTo = min(shrinkTo, firstBlocking - 1) }
            seqBook.shrinkGap(roomID: room, fromSeq: min(shrinkTo, to - 1))
            let newFrom = seqBook.state(roomID: room)?.gapFromSeq
            seqGapDropBlockedFrom = page.droppedCount > 0 ? newFrom.map { (room, $0) } : nil
            if let newFrom { seqGapFetchRecord = (room, newFrom, to, seqNow()) }
        } catch {
            AppLog.warn("chat", "gap fill failed room=\(LogFormat.id(room))", error: error)
        }
        guard current() else { return true }
        return seqBook.state(roomID: room)?.hasGap == true
    }

    /// 缺口区间 `(from, to)` 内、本进程尚未确认永久无法解析的未解密占位序号。
    private func unresolvedPlaceholderSeqs(from: Int64, to: Int64) -> [Int64] {
        timelineMessages.compactMap { message -> Int64? in
            guard message.isUndecryptedE2ee, let seq = message.roomSeq, seq > from, seq < to,
                  !seqUnrecoverablePlaceholders.contains(message.id) else { return nil }
            return seq
        }
    }

    private func retryPlaceholders(room: String, account: String, token: String, from: Int64, to: Int64, generation: Int) async {
        let candidates = timelineMessages.filter { message in
            guard message.isUndecryptedE2ee, let seq = message.roomSeq else { return false }
            return seq > from && seq < to && !seqUnrecoverablePlaceholders.contains(message.id)
        }
        for placeholder in candidates {
            do {
                let result = try await incomingResolver.resolve(
                    placeholder, source: .history, accountID: account, token: token, cachedMessage: nil
                )
                guard roomID == room, currentUserID == account, generation == seqGeneration else { return }
                guard !result.isUndecryptedE2ee else { continue }
                // 先写库再换内存：写库失败时占位保持原样（仍算未解决，缺口不清除），下次回填再试。
                do {
                    try messageCacheStore.upsertMessages(roomID: room, messages: [result.cacheDraft])
                } catch {
                    AppLog.warn("chat", "gap placeholder persist failed msg=\(LogFormat.id(result.id))", error: error)
                    continue
                }
                if let index = messages.firstIndex(where: { $0.id == result.id }) { messages[index] = result }
                if let index = olderMessages.firstIndex(where: { $0.id == result.id }) { olderMessages[index] = result }
            } catch let failure as E2eeIncomingMessageResolverError where failure.isPermanent {
                guard generation == seqGeneration else { return }
                seqUnrecoverablePlaceholders.insert(placeholder.id)
            } catch {
                AppLog.warn("chat", "gap placeholder retry failed msg=\(LogFormat.id(placeholder.id))", error: error)
            }
        }
    }
}

extension ChatMessage {
    /// 带密文却没有明文：E2EE 消息尚未（或无法）解密的占位。
    var isUndecryptedE2ee: Bool {
        encryptedContent != nil && content.isEmpty && parts.isEmpty
    }
}
