package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.upload.streamSource
import com.redcode.im.androidapp.data.upload.streamUploadMainAttachment
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.AttachmentUploadProtection
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.hasUnreadMark
import com.redcode.im.androidapp.core.model.mergeChatFolders
import com.redcode.im.androidapp.data.chat.normalizedOriginal
import com.redcode.im.androidapp.data.chat.ReadWatermark
import com.redcode.im.androidapp.data.chat.ChatReadPosition
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.core.model.ChatNotificationMode
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.FavoriteMessage
import com.redcode.im.androidapp.core.model.GlobalMessageSearchResult
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessageLinkPreview
import com.redcode.im.androidapp.core.model.MessageSticker
import com.redcode.im.androidapp.data.chat.linkPreviewSendPart
import com.redcode.im.androidapp.data.chat.linkPreviewTextPart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessageReactionSummary
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.TrendingKeyword
import com.redcode.im.androidapp.core.model.VideoThumbnailPayload
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.crash.RedCodeChatTrace
import com.redcode.im.androidapp.data.chat.withAttachmentLocalPath
import com.redcode.im.androidapp.data.chat.withAttachmentLocalPathsFrom
import com.redcode.im.androidapp.data.media.FileResourceCache
import com.redcode.im.androidapp.data.chat.ChatRemoteDataSource
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.DetachedMessageLoader
import com.redcode.im.androidapp.data.chat.PendingAcceptanceResult
import com.redcode.im.androidapp.data.chat.PendingAttachmentReconciliation
import com.redcode.im.androidapp.data.chat.isApiUuid
import com.redcode.im.androidapp.data.chat.toWireName
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.e2ee.E2eeIncomingMessageException
import com.redcode.im.androidapp.e2ee.E2eeMessageSource
import com.redcode.im.androidapp.e2ee.IncomingChatMessageResolver
import com.redcode.im.androidapp.e2ee.PlaintextIncomingMessageResolver
import com.redcode.im.androidapp.e2ee.OutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.PlaintextOutgoingTextMessageRouter
import com.redcode.im.androidapp.e2ee.AttachmentMessageRouter
import com.redcode.im.androidapp.e2ee.E2eeAttachmentPart
import com.redcode.im.androidapp.e2ee.PlaintextAttachmentMessageRouter
import com.redcode.im.androidapp.ui.i18n.AppText
import java.time.Instant
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.withContext
import java.io.File
import java.util.UUID
import java.util.concurrent.ConcurrentHashMap
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

import com.redcode.im.androidapp.core.model.MessageDeletedReason
import com.redcode.im.androidapp.data.chat.DeleteChatMode
import com.redcode.im.androidapp.data.chat.BackendSyncPage
import com.redcode.im.androidapp.data.chat.RoomSeq
import com.redcode.im.androidapp.data.chat.CatchUpIncompleteException
import com.redcode.im.androidapp.data.chat.CatchUpUnresolvedException
import com.redcode.im.androidapp.data.chat.isTransportFailure
import com.redcode.im.androidapp.data.chat.RoomSeqCatchUpScheduler
import com.redcode.im.androidapp.data.chat.RoomSeqFailureBook
import com.redcode.im.androidapp.data.chat.decodeBackendMessageOrNull
import com.redcode.im.androidapp.data.chat.DeleteChatRequest
import com.redcode.im.androidapp.data.chat.HttpMessageDeletionApi
import com.redcode.im.androidapp.data.chat.MessageBatchResult
import com.redcode.im.androidapp.data.chat.MessageDeletionEndpoints
import com.redcode.im.androidapp.data.chat.PeerEventsResponse
import com.redcode.im.androidapp.data.chat.isEndpointMissing
import com.redcode.im.androidapp.data.chat.isMessageRuntimeConflict
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements

/** 重连恢复拉取的最新窗口条数（019 T045 离线对账以该窗口为准）。 */
private const val RECOVERY_WINDOW = 100

/** [CachedRemoteChatRepository.fillGapPage] 内部哨兵：缺口已被别处改动 / 服务端不支持，这一轮作废。 */
private const val STALE_GAP = -1L

class CachedRemoteChatRepository(
    private val remoteDataSource: ChatRemoteDataSource,
    private val session: StateFlow<AuthSession?>,
    private val localRepository: RoomChatRepository,
    private val attachmentFileCache: FileResourceCache? = null,
    incomingResolver: IncomingChatMessageResolver? = null,
    outgoingRouter: OutgoingTextMessageRouter? = null,
    attachmentRouter: AttachmentMessageRouter? = null,
    private val plaintextThumbnailMode: suspend () -> Boolean = { false },
    private val streamingUploader: com.redcode.im.androidapp.data.upload.StreamingAttachmentUploader? = null,
    private val uploadProgressHub: com.redcode.im.androidapp.data.upload.UploadProgressHub? = null,
    private val thumbnailValidator: (ByteArray) -> Boolean = { com.redcode.im.androidapp.data.media.isValidThumbnail(it) },
    private val sendRetryPolicy: com.redcode.im.androidapp.data.chat.MessageSendRetryPolicy =
        com.redcode.im.androidapp.data.chat.MessageSendRetryPolicy.Default,
    /** 019 删除 / 撤回 / 删除聊天新接口；为 null 时（单测、旧装配）退回旧行为。 */
    private val deletionApi: HttpMessageDeletionApi? = null,
    private val entitlements: () -> Entitlements = { AccountEntitlements.current },
    /** 017：实时帧跳号后的补拉在这个作用域里执行（单测传测试作用域以控制虚拟时间）。 */
    seqScope: kotlinx.coroutines.CoroutineScope =
        kotlinx.coroutines.CoroutineScope(kotlinx.coroutines.SupervisorJob() + kotlinx.coroutines.Dispatchers.Default),
    /** 017：同一位置解不出时“首次失败已过 60 秒”的判定用时钟（单测可注入）。 */
    seqClockMs: () -> Long = System::currentTimeMillis,
) : ChatRepository {
    private val incomingResolver = incomingResolver ?: PlaintextIncomingMessageResolver
    private val outgoingRouter = outgoingRouter ?: PlaintextOutgoingTextMessageRouter
    private val attachmentRouter = attachmentRouter ?: PlaintextAttachmentMessageRouter
    private data class UnknownAttachment(
        val message: ChatMessage,
        val session: AuthSession,
        var reconciliation: PendingAttachmentReconciliation? = null,
    )
    private val unknownAttachments = ConcurrentHashMap<String, UnknownAttachment>()
    /** 已通过缩略图解码校验的缓存 key（避免滚动滑回时重复 readBytes + 双重解码校验）。 */
    private val validatedThumbnails = ConcurrentHashMap.newKeySet<String>()
    private val reconciliationMutex = Mutex()
    @Volatile private var attachmentClearGeneration = 0L
    private val folderState = MutableStateFlow<List<ChatFolder>>(emptyList())
    private val folderLimit = MutableStateFlow(com.redcode.im.androidapp.data.chat.DEFAULT_CHAT_FOLDER_LIMIT)
    private val v4ApiSupported = MutableStateFlow<Boolean?>(null)
    private val foldersMutex = Mutex()

    /**
     * 017：`messages/sync` 返回 404 且无业务错误码（旧服务端 / 滚动发布中的旧节点）时记下降级时刻，期间回退旧的
     * `since_id` / 最新一页逻辑。降级不是永久的：登出 / 换账号、WS 重新 authed 时重置，
     * 降级超过 [RoomSeq.SYNC_UNSUPPORTED_RETRY_MS] 后下一次补拉机会也会重试一次。
     */
    @Volatile private var seqSyncUnsupportedAtMs: Long? = null
    private val seqClock = seqClockMs

    private val seqSyncSupported: Boolean
        get() {
            val since = seqSyncUnsupportedAtMs ?: return true
            if (seqClock() - since < RoomSeq.SYNC_UNSUPPORTED_RETRY_MS) return false
            seqSyncUnsupportedAtMs = null
            return true
        }

    private fun markSeqSyncUnsupported() {
        seqSyncUnsupportedAtMs = seqClock()
    }

    override fun onRealtimeAuthenticated() {
        seqSyncUnsupportedAtMs = null
    }

    /** 017：会话列表 / 同步页给出的各房间最新序号（只用来判断落后与积压，不持久化）。 */
    private val latestSeqHints = ConcurrentHashMap<String, Long>()
    private val seqFailures = RoomSeqFailureBook(seqClockMs)

    internal fun seqFailureBookEmpty(): Boolean = seqFailures.isEmpty()

    /** 本进程内确认无法重新解析的未解密占位：上滑回填不再为它们卡住缺口。 */
    private val unrecoverablePlaceholders = ConcurrentHashMap.newKeySet<String>()
    private val seqCatchUp =
        RoomSeqCatchUpScheduler(
            scope = seqScope,
            hasOpenGap = { roomId -> localRepository.hasOpenSeqGap(roomId) },
            catchUp = { roomId -> catchUpRoom(roomId) },
        )

    init {
        localRepository.onSeqGap = { roomId -> seqCatchUp.onGap(roomId) }
    }
    private var foldersSince: String? = null
    private var foldersAccountId: String? = null
    override val chats: Flow<List<ChatSummary>> = localRepository.chats

    override fun messages(roomId: String): Flow<List<ChatMessage>> =
        localRepository.messages(roomId)

    override suspend fun refreshChats() {
        val accountId = session.value?.user?.id
        val remote = remoteDataSource.fetchChats(requireToken())
        val summaries =
            remote
                .map { it.toDomain() }
                .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
        ensureRecoveryAccount(accountId)
        localRepository.replaceSummaries(summaries)
        applyHistoryCutoffs(remote)
        // 017：会话列表的 latest_seq 只记作“该房间最新序号”，落后的房间打开时再按序号追平。
        remote.forEach { summary -> summary.latestSeq?.takeIf { it > 0 }?.let { noteLatestSeq(summary.roomId, it) } }
    }

    /**
     * 019 T045 离线对账：按 `/chats`（及 `/chats/archived`）的本人可见起点截断本地历史——离线期间在他端清空或删除聊天后，
     * 本机缓存的旧消息不再显示；删除聊天后来了新消息时，会话以空历史（只含删除后的消息）重新出现。
     */
    private suspend fun applyHistoryCutoffs(remote: List<com.redcode.im.androidapp.data.chat.BackendChatSummary>) {
        remote.forEach { summary ->
            val cutoff = summary.localHistoryCutoff ?: return@forEach
            localRepository.truncateHistoryUntil(summary.roomId, cutoff)
        }
    }

    override suspend fun refreshUnreadCounts() {
        val accountId = session.value?.user?.id
        remoteDataSource.fetchUnreadCounts(requireToken()).forEach { count ->
            ensureRecoveryAccount(accountId)
            localRepository.updateUnreadCount(roomId = count.roomId, unreadCount = count.unreadCount)
        }
    }

    override suspend fun refreshUnreadCount(roomId: String) {
        val accountId = session.value?.user?.id
        val count = remoteDataSource.fetchUnreadCount(roomId = roomId, token = requireToken())
        ensureRecoveryAccount(accountId)
        localRepository.updateUnreadCount(roomId = roomId, unreadCount = count.unreadCount)
    }

    override suspend fun refreshMessages(roomId: String, limit: Int) {
        // 017：房间已有序号状态时不再清空重写——保留已上拉的历史，只合并最新页并按序号追平。
        if (seqSyncSupported && localRepository.syncState(roomId) != null) {
            mergeLatestPage(roomId, limit)
            catchUpOrSchedule(roomId)
            return
        }
        localRepository.withRoomWriteLock(roomId) {
            val cachedById = localRepository.messagesSnapshotLocked(roomId).associateBy { it.id }
            val messages =
                remoteDataSource
                    .loadMessages(roomId = roomId, token = requireToken(), limit = limit)
                    .mapNotNull { incoming ->
                        resolveHistoryMessage(incoming, cachedById[incoming.id])
                            ?.withCachedFieldsFrom(cachedById[incoming.id])
                    }
                    .sortedWith(compareBy<ChatMessage> { it.createdAt }.thenBy { it.id })
            // 远程拉取与本地替换共用 room 写边界，等待期间的 WS 写入会在替换后执行。
            // 无 syncState 且服务端返回空页（如 relay_only 不存历史、无 room_seq）时，避免 clearMessages 误删本地已收到的 WS 消息。
            if (messages.isEmpty() && cachedById.isNotEmpty()) {
                return@withRoomWriteLock
            }
            localRepository.replaceMessagesForRefreshLocked(roomId, messages)
            // 017 D4 第 0 步：首次打开（本地没有序号状态）以最新页内最大序号建立连续已同步序号，页底之上的历史仍按 before_id 上拉。
            if (seqSyncSupported) messages.mapNotNull { it.roomSeq }.maxOrNull()?.let { localRepository.advanceSyncedLocked(roomId, it) }
        }
        // 首次建立 synced_seq 时本地可能已有更高序号的乱序行：补一次缺口检查，有缺口立刻追平。
        if (seqSyncSupported && localRepository.hasOpenSeqGap(roomId)) seqCatchUp.requestNow(roomId)
    }

    override suspend fun recoverRecentMessages(roomId: String) {
        mergeLatestPage(roomId, RECOVERY_WINDOW)
        catchUpOrSchedule(roomId)
    }

    /** 拉最新一页并以 upsert 合并（不清空已分页的历史与待发消息）；窗口内服务端不再返回的行以服务端为准（019 T045）。 */
    private suspend fun mergeLatestPage(roomId: String, limit: Int) {
        val accountId = session.value?.user?.id
        val token = requireToken()
        localRepository.withRoomWriteLock(roomId) {
            val cached = localRepository.messagesSnapshotLocked(roomId).associateBy { it.id }
            val incoming = remoteDataSource.loadMessages(roomId, token, limit = limit)
            val messages = incoming.mapNotNull { message ->
                resolveHistoryMessage(message, cached[message.id])
                    ?.withCachedFieldsFrom(cached[message.id])
            }
            ensureRecoveryAccount(accountId)
            // Upsert only: refreshMessages would discard already paged history and pending sends.
            localRepository.appendOlderMessages(roomId, messages)
            // 019 T045 离线对账：窗口内服务端不再返回的本地行（离线期间撤回、他端仅自己删除…）以服务端为准删除。
            // 保留集合用服务端返回的全部 id（含解不开的 E2EE 行、按权益返回的已删除保留行），不足一页时更早的本地行也以服务端为准。
            val newest = messages.maxOfOrNull { it.createdAt }
            if (newest != null) {
                val oldest = if (incoming.size < limit) null else messages.minOf { it.createdAt }
                localRepository.reconcileWindowLocked(roomId, incoming.map { it.id }, from = oldest, to = newest)
            }
        }
    }

    private fun noteLatestSeq(roomId: String, latest: Long) {
        latestSeqHints.merge(roomId, latest) { old, new -> maxOf(old, new) }
    }

    /**
     * 最新页已写入后按序号追平：统一交给调度器（同一房间同一时刻只有一个补拉流程），等这一轮结束再返回；
     * 失败不抛（最新页已可用），调度器按 1/2/5/10 s 退避重试。
     */
    private suspend fun catchUpOrSchedule(roomId: String) {
        retryPlaceholdersOnEntry(roomId)
        seqCatchUp.requestAndAwait(roomId)
    }

    /** 进房 / 恢复（会话就绪后）时重试该房间仍可恢复的未解密占位；失败一律忽略（下次进房再试）。 */
    private suspend fun retryPlaceholdersOnEntry(roomId: String) {
        val accountId = session.value?.user?.id ?: return
        try {
            localRepository.withRoomWriteLock(roomId) {
                ensureRecoveryAccount(accountId)
                retryPlaceholdersLocked(roomId, Long.MAX_VALUE)
            }
        } catch (cancelled: CancellationException) {
            throw cancelled
        } catch (_: Exception) {
        }
    }

    /**
     * 017 D4：按序号追平 [roomId]。没有序号状态或服务端不支持（404）返回 false（调用方沿用旧逻辑）；失败抛异常。
     * 每页：拉取（不持锁）→ 房间写锁内写入并把连续已同步序号推进到 `through_seq`。
     * 首页判断积压（`latest_seq - synced_seq` 超过阈值）时不逐页追平，改为只加载最新一页并记缺口边界。
     */
    internal suspend fun catchUpRoom(roomId: String): Boolean {
        if (!seqSyncSupported) return false
        val accountId = session.value?.user?.id
        val token = requireToken()
        var state = localRepository.syncState(roomId) ?: return false
        val startSynced = state.syncedSeq
        var firstPage = true
        var pages = 0
        while (pages++ < RoomSeq.MAX_CATCH_UP_PAGES) {
            val after = state.syncedSeq
            val hint = latestSeqHints[roomId]
            if (firstPage && hint != null && RoomSeq.isBacklog(after, hint)) {
                state = enterBacklog(roomId, accountId, token, after, hint) ?: return seqSyncSupported
                firstPage = false
                if (state.syncedSeq >= (latestSeqHints[roomId] ?: 0L)) return true
                continue
            }
            val page = remoteDataSource.syncMessages(roomId, token, after, RoomSeq.SYNC_PAGE)
            if (page == null) {
                markSeqSyncUnsupported()
                return false
            }
            noteLatestSeq(roomId, page.latestSeq)
            if (firstPage && RoomSeq.isBacklog(after, page.latestSeq)) {
                state = enterBacklog(roomId, accountId, token, after, page.latestSeq) ?: return seqSyncSupported
                firstPage = false
                if (state.syncedSeq >= page.latestSeq) return true
                continue
            }
            firstPage = false
            state = applySyncPage(roomId, accountId, page) ?: return true
            // 本地已有的更新消息（最新页、乱序帧）并入后可能已追上最新序号：不再多拉一页空页。
            if (!page.hasMore || state.syncedSeq >= page.latestSeq) return true
        }
        // 页数用尽仍落后：交给调度器稍后再来一轮（L3）。
        throw CatchUpIncompleteException(progressed = state.syncedSeq > startSynced)
    }

    /**
     * 积压：只加载最新一页（按序号取 `latest - 页大小` 之后），连续已同步序号推到该页的 `through_seq`，
     * 其下记为缺口边界；本地更早的缓存删除，避免最新页之上悬着不连续的旧消息。返回新状态；服务端不支持或房间已被清掉时返回 null。
     */
    private suspend fun enterBacklog(roomId: String, accountId: String?, token: String, oldSynced: Long, latest: Long): RoomSyncStateEntity? {
        val gapTo = maxOf(oldSynced, latest - RoomSeq.SYNC_PAGE)
        val page = remoteDataSource.syncMessages(roomId, token, gapTo, RoomSeq.SYNC_PAGE)
        if (page == null) {
            markSeqSyncUnsupported()
            return null
        }
        noteLatestSeq(roomId, page.latestSeq)
        return localRepository.withRoomWriteLock(roomId) {
            ensureRecoveryAccount(accountId)
            if (localRepository.syncState(roomId) == null) return@withRoomWriteLock null
            val resolve = resolveSyncPage(roomId, page, anchorSynced = gapTo)
            val messages = resolve.messages
            localRepository.appendSyncedMessagesLocked(roomId, messages)
            if (resolve.failure != null) throw resolve.failure
            val oldest = messages.minOfOrNull { it.createdAt.toEpochMilli() } ?: Long.MIN_VALUE
            localRepository.enterBacklogGapLocked(roomId, syncedSeq = resolve.safeThrough, gapTo = gapTo, oldestPageMillis = oldest)
            resolve.gapTo?.let { localRepository.raiseGapLocked(roomId, it) }
            localRepository.syncState(roomId)
        }
    }

    private suspend fun applySyncPage(roomId: String, accountId: String?, page: BackendSyncPage): RoomSyncStateEntity? =
        localRepository.withRoomWriteLock(roomId) {
            ensureRecoveryAccount(accountId)
            // 拉取期间房间被清掉（退出登录 / 删除房间）：不再写入。
            val state = localRepository.syncState(roomId) ?: return@withRoomWriteLock null
            val resolve = resolveSyncPage(roomId, page, anchorSynced = state.syncedSeq)
            localRepository.appendSyncedMessagesLocked(roomId, resolve.messages)
            if (resolve.failure != null) {
                // 解不出的消息不能当成已同步：只推进到第一个解不出的序号之前，然后失败（调度器退避重试）。
                if (resolve.safeThrough > state.syncedSeq) localRepository.advanceSyncedLocked(roomId, resolve.safeThrough)
                throw resolve.failure
            }
            localRepository.advanceSyncedLocked(roomId, resolve.safeThrough)
            resolve.gapTo?.let { localRepository.raiseGapLocked(roomId, it) }
            localRepository.syncState(roomId)
        }

    /** 一页 sync 的解析结果。[safeThrough]：连续已同步序号最多可推进到的位置；[failure] 非空表示本页没解完（调用方写入已解出的部分后抛出）。 */
    private class SyncResolve(
        val messages: List<ChatMessage>,
        val safeThrough: Long,
        /** 放弃后降级 / 丢弃留下的缺口上界（含）；没有为 null。 */
        val gapTo: Long? = null,
        val failure: Exception? = null,
    )

    private class SyncPageIncompleteException(message: String) : CatchUpUnresolvedException(message)

    /**
     * 解析一页 sync 消息，不静默丢消息（017 口径，与 iOS 一致）：
     * - 网络 / 传输类错误：整页失败向上抛，不计数、只退避；
     * - E2EE 类失败与解码类丢弃（HTTP 层解码失败的 [BackendSyncPage.droppedCount]、resolve 的非传输异常）：
     *   同一位置计数，序号只推进到第一个解不出的位置之前（序号读不出则一步不推进）并让本页失败；
     * - 次数超过 [RoomSeq.MAX_AUTOMATIC_RETRIES] 且首次失败已过 [RoomSeq.DEGRADE_AFTER_MS] 才放弃：E2EE 类降级为
     *   未解密占位（缓存里已有明文则沿用缓存）、解码类没有可用内容不写占位，区间记为缺口后越过。
     * 必须在房间写锁内调用；[anchorSynced] 是本页的起点序号（失败位置的基准）。
     */
    private suspend fun resolveSyncPage(roomId: String, page: BackendSyncPage, anchorSynced: Long): SyncResolve {
        val cached = localRepository.messagesSnapshotLocked(roomId).associateBy { it.id }
        val resolved = ArrayList<ChatMessage>()
        val e2eeFailed = ArrayList<BackendChatMessage>()
        var droppedCount = page.droppedCount
        var droppedSeqKnown = page.droppedCount == 0 || page.droppedMinSeq != null
        var droppedMin = page.droppedMinSeq
        for (message in page.messages.sortedBy { it.roomSeq ?: Long.MAX_VALUE }) {
            val cachedMessage = cached[message.id]
            val cachedPlaceholder = cachedMessage?.takeIf { it.messageType == RoomSeq.UNDECRYPTED_MESSAGE_TYPE }
            // 已确认无法恢复的占位沿用；其余占位不能当“已解密缓存”交给解析器（否则占位文字会被当成明文），按全新消息重新解析。
            if (cachedPlaceholder != null) {
                // 已有占位只尝试一次重新解析：成功就替换；失败（含传输 / 会话状态类）原样保留，不计数、不挡住这一页——
                // 占位的恢复在进房 / 会话就绪时单独重试，不能让它卡住补拉或更早历史的回填（M-1）。
                if (message.id !in unrecoverablePlaceholders) {
                    try {
                        resolved += incomingResolver.resolve(message, E2eeMessageSource.History, null).withCachedFieldsFrom(cachedMessage)
                        continue
                    } catch (error: CancellationException) {
                        throw error
                    } catch (_: Exception) {
                    }
                }
                resolved += cachedPlaceholder
                continue
            }
            try {
                resolved += incomingResolver.resolve(message, E2eeMessageSource.History, cachedMessage.takeIf { cachedPlaceholder == null }).withCachedFieldsFrom(cachedMessage)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (isTransportFailure(error)) throw error
                if (error is E2eeIncomingMessageException) {
                    e2eeFailed += message
                } else {
                    RedCodeChatTrace.append("seq room=$roomId stage=drop-unresolvable message=${message.id} error=${error.javaClass.simpleName}")
                    droppedCount++
                    val seq = message.roomSeq
                    if (seq == null) droppedSeqKnown = false else droppedMin = minOf(droppedMin ?: seq, seq)
                }
            }
        }
        val dropped = droppedCount > 0
        if (!dropped && e2eeFailed.isEmpty()) return SyncResolve(resolved, page.throughSeq)

        val dropSafe = if (dropped) (if (droppedSeqKnown && droppedMin != null) maxOf(droppedMin - 1, anchorSynced) else anchorSynced) else Long.MAX_VALUE
        val failedSeqs = e2eeFailed.map { it.roomSeq }
        val failSafe =
            when {
                e2eeFailed.isEmpty() -> Long.MAX_VALUE
                failedSeqs.any { it == null } -> anchorSynced
                else -> maxOf(failedSeqs.filterNotNull().min() - 1, anchorSynced)
            }
        val safe = minOf(dropSafe, failSafe)
        val attempts = seqFailures.record(roomId, safe)
        val giveUp = attempts > RoomSeq.MAX_AUTOMATIC_RETRIES && seqFailures.ageMs(roomId, safe) >= RoomSeq.DEGRADE_AFTER_MS
        if (!giveUp) {
            return SyncResolve(
                resolved,
                safe,
                failure = SyncPageIncompleteException("room=$roomId unresolved messages dropped=$droppedCount e2ee=${e2eeFailed.size} attempt=$attempts"),
            )
        }
        RedCodeChatTrace.append("seq room=$roomId stage=give-up dropped=$droppedCount e2ee=${e2eeFailed.size} from=$safe")
        seqFailures.reset(roomId)
        val placeholders = e2eeFailed.map { undecryptedPlaceholder(it, cached[it.id]) }
        var gapTo = 0L
        if (dropped) gapTo = maxOf(gapTo, page.throughSeq)
        failedSeqs.forEach { gapTo = maxOf(gapTo, it ?: page.throughSeq) }
        return SyncResolve(resolved + placeholders, maxOf(page.throughSeq, anchorSynced), gapTo = gapTo.takeIf { it > 0 })
    }

    /** 缓存里已有明文就沿用，否则降级为未解密占位（保留密文原文 `rawJson` 以便之后重新解析）。 */
    private fun undecryptedPlaceholder(message: BackendChatMessage, cached: ChatMessage?): ChatMessage {
        if (cached != null && cached.messageType != RoomSeq.UNDECRYPTED_MESSAGE_TYPE) return cached
        return message.toDomain().copy(
            text = AppText.string(R.string.g4_e2ee_undecryptable),
            parts = emptyList(),
            messageType = RoomSeq.UNDECRYPTED_MESSAGE_TYPE,
        )
    }

    private suspend fun unresolvedPlaceholders(roomId: String, upTo: Long): List<ChatMessage> =
        localRepository.messagesSnapshotLocked(roomId).filter {
            it.messageType == RoomSeq.UNDECRYPTED_MESSAGE_TYPE && (it.roomSeq ?: 0L) <= upTo && it.id !in unrecoverablePlaceholders
        }

    /** 上滑回填前重新解析缺口内的未解密占位：成功就替换并写库；确定无法解析的记为不可恢复，不再卡住缺口。房间写锁内调用。 */
    private suspend fun retryPlaceholdersLocked(roomId: String, upTo: Long) {
        for (placeholder in unresolvedPlaceholders(roomId, upTo)) {
            val backend =
                placeholder.rawJson?.let {
                    try {
                        decodeBackendMessageOrNull(placeholderJson, placeholderJson.parseToJsonElement(it), "placeholder")
                    } catch (_: Exception) {
                        null
                    }
                }
            if (backend == null) {
                unrecoverablePlaceholders += placeholder.id
                continue
            }
            try {
                val result = incomingResolver.resolve(backend, E2eeMessageSource.History, null)
                localRepository.appendSyncedMessagesLocked(roomId, listOf(result.withCachedFieldsFrom(placeholder)), prune = false)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                // 传输错误与会话状态类错误（未登录 / 被阻断 / 未就绪）可重试；只有真正的解密失败才标记为不可恢复。
                if (isTransportFailure(error) || (error is E2eeIncomingMessageException && error.sessionState)) continue
                unrecoverablePlaceholders += placeholder.id
            }
        }
    }

    private val placeholderJson = kotlinx.serialization.json.Json { ignoreUnknownKeys = true }

    /**
     * 上滑到缺口：先重新解析区间内的占位，再按序号从缺口边界向下补回（`after_seq = gapTo - 页大小`）。
     * 一页的 `through_seq` 没覆盖到缺口边界时继续按 through 往上取，直到覆盖；覆盖不了（无进展 / 页数用尽）缺口原样保留，
     * 不留没记录的空洞。占位不阻塞缺口下移（M-1）；没有进展时返回 false。
     */
    private suspend fun fillGapPage(roomId: String, gapTo: Long): Boolean {
        val accountId = session.value?.user?.id
        val token = requireToken()
        localRepository.withRoomWriteLock(roomId) {
            ensureRecoveryAccount(accountId)
            if (localRepository.syncState(roomId)?.gapTo == gapTo) retryPlaceholdersLocked(roomId, gapTo)
        }
        val after = maxOf(0L, gapTo - RoomSeq.SYNC_PAGE)
        var cursor = after
        var pages = 0
        while (cursor < gapTo && pages++ < RoomSeq.MAX_CATCH_UP_PAGES) {
            val page = remoteDataSource.syncMessages(roomId, token, cursor, RoomSeq.SYNC_PAGE)
            val covered =
                localRepository.withRoomWriteLock(roomId) {
                    ensureRecoveryAccount(accountId)
                    // 缺口已被别处补过 / 移动（裁剪、再次积压）：这一页作废，下次上滑按新边界来。
                    if (localRepository.syncState(roomId)?.gapTo != gapTo) return@withRoomWriteLock STALE_GAP
                    if (page == null) {
                        markSeqSyncUnsupported()
                        localRepository.setGapLocked(roomId, null)
                        return@withRoomWriteLock STALE_GAP
                    }
                    val resolve = resolveSyncPage(roomId, page, anchorSynced = cursor)
                    localRepository.appendSyncedMessagesLocked(roomId, resolve.messages, prune = false)
                    if (resolve.failure != null) throw resolve.failure
                    // 回填路径的放弃与补拉同口径（见 [resolveSyncPage]）：放弃前整页失败抛出、缺口不动；放弃后越过，
                    // 放弃的解码类消息没有可用内容，不再记录（缺口随回填覆盖清除，不会因它永远清不掉）。
                    // 覆盖性由 through_seq 保证（合法空号不是缺号），所以不能用“本地序号是否连续”判断。
                    resolve.safeThrough
                }
            if (covered == STALE_GAP) return true // 缺口已被别处移动，状态变了，上层按新状态再来
            if (covered <= cursor) break
            cursor = covered
        }
        if (cursor < gapTo) return false // 没有进展：不能让上层反复触发
        localRepository.withRoomWriteLock(roomId) {
            ensureRecoveryAccount(accountId)
            if (localRepository.syncState(roomId)?.gapTo != gapTo) return@withRoomWriteLock
            // 占位只阻塞它自己的恢复，不阻塞更早历史的加载：缺口照常下移到 after（补到 0 即清除），
            // 仍可恢复的占位留在库里，进房 / 会话就绪时由 [retryPlaceholdersOnEntry] 重试（或再次回填经过它时重试）。
            localRepository.setGapLocked(roomId, if (after <= 0L) null else after)
        }
        return true
    }

    /**
     * FR-050 单条容错：一条消息转换失败只跳过该条并记日志（不含正文），整页其余照常。
     * E2EE 解密失败（[E2eeIncomingMessageException]）保持原有语义继续抛出。
     */
    private suspend fun resolveHistoryMessage(incoming: BackendChatMessage, cached: ChatMessage?): ChatMessage? =
        try {
            // 缓存里的未解密占位不是明文，不能当“已解密缓存”交给解析器（与 resolveSyncPage 一致）。
            incomingResolver.resolve(incoming, E2eeMessageSource.History, cached?.takeUnless { it.messageType == RoomSeq.UNDECRYPTED_MESSAGE_TYPE })
        } catch (error: kotlinx.coroutines.CancellationException) {
            throw error
        } catch (error: E2eeIncomingMessageException) {
            throw error
        } catch (error: Exception) {
            RedCodeChatTrace.append("history room=${incoming.roomId} stage=skip-unresolvable message=${incoming.id} error=${error.javaClass.simpleName}")
            null
        }

    private suspend fun ensureRecoveryAccount(accountId: String?) {
        kotlinx.coroutines.currentCoroutineContext().ensureActive()
        if (accountId == null || session.value?.user?.id != accountId) throw kotlinx.coroutines.CancellationException("Chat account changed")
    }

    override suspend fun activateRoom(roomId: String) = localRepository.activateRoom(roomId)

    override suspend fun deactivateRoom(roomId: String) = localRepository.deactivateRoom(roomId)

    override suspend fun searchMessages(roomId: String, query: String, limit: Int): List<ChatMessage> =
        localRepository.searchMessages(roomId = roomId, query = query, limit = limit)

    override suspend fun loadOlderMessages(roomId: String, limit: Int): Boolean {
        // 017：积压后留有缺口边界时，上滑先按序号把缺口补回来；缺口没补完之前一定还有更早的历史，不能当作“没有更早消息”。
        val gapTo = if (seqSyncSupported) localRepository.syncState(roomId)?.gapTo else null
        if (gapTo != null) {
            // 没有进展（页数用尽 / 服务端不前进）返回 false，上层停止触发，不热循环。
            return fillGapPage(roomId, gapTo)
        }
        val currentMessages = localRepository.messages(roomId).first()
        val beforeId = currentMessages.firstOrNull { it.id.isApiUuid() }?.id ?: return false
        val existingIds = currentMessages.map { it.id }.toSet()
        val older =
            remoteDataSource
                .loadMessages(roomId = roomId, token = requireToken(), limit = limit, beforeId = beforeId)
                .mapNotNull { incoming ->
                    resolveHistoryMessage(incoming, currentMessages.firstOrNull { it.id == incoming.id })
                }
                .filterNot { it.id in existingIds }
        if (older.isEmpty()) return false
        localRepository.appendOlderMessages(
            roomId = roomId,
            messages = older,
        )
        return true
    }

    private val pinnedChanges =
        kotlinx.coroutines.flow.MutableSharedFlow<String>(
            extraBufferCapacity = 16,
            onBufferOverflow = kotlinx.coroutines.channels.BufferOverflow.DROP_OLDEST,
        )
    private val detachedLoader by lazy {
        DetachedMessageLoader(
            remote = remoteDataSource,
            resolver = this.incomingResolver,
            token = ::requireToken,
            cachedMessages = { roomId -> localRepository.messages(roomId).first() },
        )
    }

    override val pinnedMessageChanges: Flow<String> = pinnedChanges

    override fun notifyPinnedMessagesChanged(roomId: String) {
        pinnedChanges.tryEmit(roomId)
    }

    override suspend fun fetchPinnedMessages(roomId: String): List<ChatMessage>? {
        val accountId = session.value?.user?.id
        return detachedLoader.pinned(roomId).also { ensureRecoveryAccount(accountId) }
    }

    override suspend fun fetchMessageContext(roomId: String, messageId: String, limit: Int): List<ChatMessage> {
        val accountId = session.value?.user?.id
        return detachedLoader.around(roomId, messageId, limit).also { ensureRecoveryAccount(accountId) }
    }

    override suspend fun fetchMessagesDetached(roomId: String, beforeId: String?, sinceId: String?, limit: Int): List<ChatMessage> {
        val accountId = session.value?.user?.id
        return detachedLoader.page(roomId, beforeId, sinceId, limit).also { ensureRecoveryAccount(accountId) }
    }

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
    ): ChatMessage = sendText(roomId, senderId, senderName, text, quotedMessageId, originalText = null)

    override suspend fun sendText(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage {
        val normalized = text.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_empty) }
        val quotedMessage = quotedMessageId?.let { localRepository.findMessage(it)?.toQuote() }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalized,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                originalText = originalText.normalizedOriginal(normalized),
            )
        localRepository.applyIncomingMessage(pending, currentUserId = senderId)
        return try {
            sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
        } catch (error: kotlinx.coroutines.CancellationException) {
            throw error
        } catch (error: Exception) {
            throw com.redcode.im.androidapp.data.chat.MessageSendFailure(pending.id, error)
        }
    }

    override suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
    ): ChatMessage = sendAttachmentReference(roomId, senderId, senderName, text, parts, quotedMessageId, originalText = null)

    override suspend fun sendAttachmentReference(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String?,
        parts: List<MessagePart>,
        quotedMessageId: String?,
        originalText: String?,
    ): ChatMessage {
        val normalizedText = text?.trim().orEmpty()
        val normalizedParts = parts.normalizedForSend(normalizedText)
        require(normalizedText.isNotBlank() || normalizedParts.isNotEmpty()) { AppText.string(R.string.g3_message_content_empty) }
        val quotedMessage = quotedMessageId?.let { localRepository.findMessage(it)?.toQuote() }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalizedText,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                parts = normalizedParts,
                originalText = originalText.normalizedOriginal(normalizedText),
            )
        localRepository.applyIncomingMessage(pending, currentUserId = senderId)
        return sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
    }

    override fun uploadsEncrypted(): Boolean = attachmentRouter.encryptsUploads()

    override suspend fun fetchAttachmentDownloadUrl(roomId: String, key: String, expiresInSeconds: Int): String? =
        remoteDataSource.fetchAttachmentDownloadUrl(
            roomId = roomId,
            key = key,
            token = requireToken(),
            expiresInSeconds = expiresInSeconds,
        )

    override suspend fun uploadAndSendAttachment(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
    ): ChatMessage =
        uploadAndSendAttachmentWithAcceptance(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = type,
            text = text,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
            onPendingAcceptance = {},
        )

    override suspend fun uploadAndSendAttachmentWithAcceptance(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
    ): ChatMessage =
        uploadAndSendAttachmentWithAcceptance(
            roomId, senderId, senderName, file, type, text, quotedMessageId, onProgress, onPendingAcceptance, originalText = null,
        )

    override suspend fun uploadAndSendAttachmentWithAcceptance(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit,
        originalText: String?,
    ): ChatMessage {
        return uploadAttachment(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = type,
            text = text,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
            onPendingAcceptance = onPendingAcceptance,
            originalText = originalText,
        )
    }

    override suspend fun uploadAndSendSticker(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        sticker: MessageSticker,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
    ): ChatMessage =
        uploadAttachment(
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            file = file,
            type = MessagePartType.Image,
            text = null,
            quotedMessageId = quotedMessageId,
            onProgress = onProgress,
            sticker = sticker,
        )

    override suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview?,
    ): ChatMessage =
        sendTextWithLinkPreview(roomId, senderId, senderName, text, quotedMessageId, linkPreviewToken, draftPreview, originalText = null)

    override suspend fun sendTextWithLinkPreview(
        roomId: String,
        senderId: String,
        senderName: String,
        text: String,
        quotedMessageId: String?,
        linkPreviewToken: String,
        draftPreview: MessageLinkPreview?,
        originalText: String?,
    ): ChatMessage {
        val normalized = text.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_empty) }
        val quotedMessage = quotedMessageId?.let { localRepository.findMessage(it)?.toQuote() }
        val pending =
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalized,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                parts = listOf(linkPreviewTextPart(normalized, linkPreviewToken, draftPreview)),
                originalText = originalText.normalizedOriginal(normalized),
            )
        localRepository.applyIncomingMessage(pending, currentUserId = senderId)
        return try {
            sendPending(pending, quotedMessageId = quotedMessageId, retry = false)
        } catch (error: kotlinx.coroutines.CancellationException) {
            throw error
        } catch (error: Exception) {
            throw com.redcode.im.androidapp.data.chat.MessageSendFailure(pending.id, error)
        }
    }

    private suspend fun uploadAttachment(
        roomId: String,
        senderId: String,
        senderName: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        text: String?,
        quotedMessageId: String?,
        onProgress: (String, Float) -> Unit,
        originalMessage: ChatMessage? = null,
        requestToken: String? = null,
        requestClearGeneration: Long? = null,
        onPendingAcceptance: (PendingAcceptanceResult) -> Unit = {},
        sticker: MessageSticker? = null,
        originalText: String? = null,
    ): ChatMessage {
        val active = session.value ?: error(AppText.string(R.string.g3_login_first))
        check(active.user.id == senderId) { AppText.string(R.string.g3_attach_sender_mismatch) }
        val token = requestToken ?: active.tokens.accessToken.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g3_login_first))
        val clearGeneration = requestClearGeneration ?: attachmentClearGeneration
        suspend fun checkAccount() {
            ensureRecoveryAccount(senderId)
            if (attachmentClearGeneration != clearGeneration) throw kotlinx.coroutines.CancellationException(AppText.string(R.string.g3_attach_local_cleared))
        }
        suspend fun persistAttachmentMessage(message: ChatMessage) {
            localRepository.withRoomWriteLock(roomId) {
                reconciliationMutex.withLock {
                    checkAccount()
                    localRepository.upsertMessageLocked(message)
                }
            }
        }
        checkAccount()
        val normalizedText = text?.trim().orEmpty()
        require(normalizedText.isNotBlank() || file.contentSize > 0L) { AppText.string(R.string.g3_message_content_empty) }
        val quotedMessage = quotedMessageId?.let { localRepository.findMessage(it)?.toQuote() }
        checkAccount()
        var pending = originalMessage?.copy(status = MessageStatus.Pending) ?:
            ChatMessage(
                id = "local-${UUID.randomUUID()}",
                roomId = roomId,
                senderId = senderId,
                senderName = senderName,
                text = normalizedText,
                status = MessageStatus.Pending,
                createdAt = Instant.now(),
                quotedMessage = quotedMessage,
                originalText = originalText.normalizedOriginal(normalizedText),
                parts =
                    listOf(
                        MessagePart(
                            position = 0,
                            type = type,
                            sticker = sticker?.takeIf { type == MessagePartType.Image },
                            attachment =
                                MessageAttachment(
                                    key = "local/${file.fileName}",
                                    name = file.fileName,
                                    mime = file.mime,
                                    size = file.contentSize,
                                    width = file.width,
                                    height = file.height,
                                    durationMs = file.durationMs,
                                    localPath = file.localPath,
                                    thumbnailLocalPath = file.videoThumbnail?.localPath,
                                    uploadProtection = when (file.expectedUploadEncrypted) {
                                        true -> AttachmentUploadProtection.Encrypted
                                        false -> AttachmentUploadProtection.Plaintext
                                        null -> AttachmentUploadProtection.NotStarted
                                    },
                                ),
                        ),
                    ),
            )
        var accepted = false
        var handoffFinished = false
        var sendStarted = false
        try {
            if (originalMessage == null) {
                localRepository.withRoomWriteLock(roomId) {
                    reconciliationMutex.withLock {
                        checkAccount()
                        check(unknownAttachments.values.none {
                            it.message.roomId == roomId && it.message.senderId == senderId && it.reconciliation == null
                        }) { AppText.string(R.string.g3_attach_state_unconfirmed) }
                        localRepository.acceptPendingMessageLocked(pending, currentUserId = senderId, onPendingAcceptance = { result ->
                            if (result is PendingAcceptanceResult.Accepted) accepted = true
                            if (result is PendingAcceptanceResult.Unknown) unknownAttachments[pending.id] = UnknownAttachment(pending, active)
                            onPendingAcceptance(result)
                            if (result is PendingAcceptanceResult.Accepted) checkRetryAccount(senderId)
                        })
                    }
                }
            } else {
                localRepository.withRoomWriteLock(roomId) {
                    reconciliationMutex.withLock {
                        checkAccount()
                        localRepository.applyIncomingMessageLocked(pending, currentUserId = senderId)
                    }
                }
            }
            handoffFinished = true
            checkAccount()
            onProgress(pending.id, 0.05f)
            checkAccount()
            val thumbnailAllowed = file.expectedUploadEncrypted != true && (file.thumbnailKey != null || file.videoThumbnail != null) &&
                attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()
            val thumbnailKey = if (!thumbnailAllowed) null else
                file.thumbnailKey
                    ?.takeIf { it.isNotBlank() }
                    ?: file.videoThumbnail?.let { thumbnail ->
                        // 封面只是增强：上传失败降级为无封面继续发主附件；取消原样抛出，账号切换由 checkAccount 再抛。
                        val uploadedThumbnail =
                            try {
                                uploadThumbnail(
                                    roomId = roomId,
                                    thumbnail = thumbnail,
                                    token = token,
                                    messageId = pending.id,
                                    onProgress = onProgress,
                                    checkAccount = ::checkAccount,
                                )
                            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                                throw cancelled
                            } catch (error: Exception) {
                                // 仅传输/HTTP 类失败降级；runtime 模式变化等状态错误仍须中止发送。
                                if (error !is java.io.IOException && error !is com.redcode.im.androidapp.network.NetworkFailure) throw error
                                RedCodeChatTrace.append("attachment room=$roomId stage=thumbnail-degraded error=${error.javaClass.simpleName}")
                                null
                            }
                        checkAccount()
                        uploadedThumbnail?.also { (key, localPath) ->
                            pending = pending.withAttachment { it.copy(thumbnailKey = key, thumbnailLocalPath = localPath ?: it.thumbnailLocalPath) }
                            persistAttachmentMessage(pending)
                        }?.first
                    }
            pending = pending.withAttachment { it.copy(thumbnailKey = thumbnailKey) }
            checkAccount()
            if (thumbnailKey != null) {
                persistAttachmentMessage(pending)
            }
            onProgress(pending.id, 0.25f)
            checkAccount()
            val uploaded =
                uploadMainAttachment(
                    roomId = roomId,
                    file = file,
                    type = type,
                    token = token,
                    messageId = pending.id,
                    progressFrom = if (thumbnailKey != null) 0.25f else 0.15f,
                    progressTo = 0.85f,
                    onProgress = onProgress,
                    checkAccount = ::checkAccount,
                    onProtectionKnown = { encrypted ->
                        checkAccount()
                        pending = pending.withAttachment { it.copy(uploadProtection = if (encrypted) AttachmentUploadProtection.Encrypted else AttachmentUploadProtection.Plaintext) }
                        persistAttachmentMessage(pending)
                    },
                )
            checkAccount()
            pending =
                pending.withAttachment {
                    it.copy(
                        key = uploaded.key,
                        localPath = uploaded.localPath,
                    )
                }
            persistAttachmentMessage(pending)
            if (thumbnailKey != null) check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "附件上传期间 runtime 已变化" }
            onProgress(pending.id, 0.9f)
            checkAccount()
            sendStarted = true
            val sent =
                sendPending(
                    pending,
                    quotedMessageId,
                    retry = false,
                    attachmentParts = uploaded.attachmentParts,
                    requestToken = token,
                    requestAccountId = senderId,
                    requestClearGeneration = clearGeneration,
                )
            onProgress(pending.id, 1f)
            return sent
        } catch (error: Throwable) {
            RedCodeChatTrace.append("attachment room=$roomId stage=upload-failed message=${pending.id} error=${error.javaClass.simpleName}:${error.message}")
            if (originalMessage == null && accepted) {
                withContext(NonCancellable) {
                    try {
                        reconciliationMutex.withLock {
                            if (attachmentClearGeneration == clearGeneration && session.value?.user?.id == senderId) {
                                // 请求发出前（仍在上传阶段）的取消/失败，服务端不可能已收到消息，直接标记失败即可重试；
                                // 只有发送请求已发出后结果不明，才需要“可能已送达”的 Interrupted 提示。
                                val status = if (!handoffFinished || (error is kotlinx.coroutines.CancellationException && sendStarted)) {
                                    MessageStatus.Interrupted
                                } else {
                                    MessageStatus.Failed
                                }
                                localRepository.updatePendingMessageStatus(pending, status)
                            }
                        }
                    } catch (recoveryError: Throwable) {
                        if (recoveryError !== error) error.addSuppressed(recoveryError)
                    }
                }
            }
            throw error
        } finally {
            uploadProgressHub?.clear(pending.id)
        }
    }

    private suspend fun uploadThumbnail(
        roomId: String,
        thumbnail: com.redcode.im.androidapp.core.model.VideoThumbnailPayload,
        token: String,
        messageId: String,
        onProgress: (String, Float) -> Unit,
        checkAccount: suspend () -> Unit,
    ): Pair<String, String?> {
        require(thumbnail.bytes.isNotEmpty() && thumbnail.bytes.size <= 1024 * 1024) { "缩略图大小无效" }
        require(thumbnail.mime in setOf("image/jpeg", "image/png")) { "缩略图类型无效" }
        check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "当前模式不支持明文缩略图" }
        checkAccount()
        val descriptor =
            remoteDataSource.requestAttachmentSignature(
                roomId = roomId,
                partType = "image",
                purpose = "thumbnail",
                filename = thumbnail.fileName,
                contentType = thumbnail.mime,
                fileSize = thumbnail.bytes.size.toLong(),
                token = token,
            )
        checkAccount()
        if (!descriptor.success) {
            error(descriptor.message.ifBlank { AppText.string(R.string.g3_video_cover_sign_failed) })
        }
        val key =
            descriptor.key
                ?.takeIf { it.isNotBlank() }
                ?: descriptor.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("视频封面签名响应缺少 key")
        descriptor.signature?.let { signature ->
            check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "缩略图上传期间 runtime 已变化" }
            checkAccount()
            remoteDataSource.uploadAttachmentBytesWithProgress(
                signature = signature,
                bytes = thumbnail.bytes,
                contentType = thumbnail.mime,
            ) { written, total ->
                onProgress(messageId, progressInRange(from = 0.05f, to = 0.25f, written = written, total = total))
            }
            checkAccount()
        }
        check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) { "缩略图上传期间 runtime 已变化" }
        checkAccount()
        val commit = remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = thumbnail.bytes.size.toLong(), token = token)
        checkAccount()
        if (!commit.success) {
            error(commit.message.ifBlank { AppText.string(R.string.g3_video_cover_commit_failed) })
        }
        val cached = attachmentFileCache?.put(key = key, bytes = thumbnail.bytes, expectedSize = thumbnail.bytes.size.toLong())
        checkAccount()
        return key to (thumbnail.localPath?.takeIf { File(it).isFile } ?: cached?.localPath ?: thumbnail.localPath)
    }

    private data class UploadedMainAttachment(
        val key: String,
        val localPath: String?,
        val attachmentParts: List<E2eeAttachmentPart>,
    )

    private suspend fun uploadMainAttachment(
        roomId: String,
        file: AttachmentUploadPayload,
        type: MessagePartType,
        token: String,
        messageId: String,
        progressFrom: Float,
        progressTo: Float,
        onProgress: (String, Float) -> Unit,
        checkAccount: suspend () -> Unit,
        onProtectionKnown: suspend (Boolean) -> Unit,
    ): UploadedMainAttachment {
        val uploader = streamingUploader
        val streamSource = file.streamSource()
        if (uploader != null && streamSource != null && !attachmentRouter.encryptsUploads()) {
            val streamed =
                streamUploadMainAttachment(
                    uploader = uploader,
                    hub = uploadProgressHub,
                    roomId = roomId,
                    file = file,
                    source = streamSource,
                    type = type,
                    token = token,
                    messageId = messageId,
                    onFraction = { fraction -> onProgress(messageId, progressFrom + (progressTo - progressFrom) * fraction) },
                    checkAccount = checkAccount,
                    onProtectionKnown = onProtectionKnown,
                    stillPlaintext = { !attachmentRouter.encryptsUploads() },
                    commit = { key, size -> remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = size, token = token) },
                    cache = attachmentFileCache,
                )
            return UploadedMainAttachment(key = streamed.key, localPath = streamed.localPath, attachmentParts = emptyList())
        }
        // 内存通道（E2EE 整体加密 / 无本地文件的小载荷）：E2EE 在读入前先做大小保护。
        if (attachmentRouter.encryptsUploads() && file.contentSize > com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES) {
            throw IllegalArgumentException(AppText.string(R.string.attachment_too_large_for_e2ee, com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES / (1024L * 1024L)))
        }
        val plainBytes = file.readAllBytes().takeIf { it.isNotEmpty() }
            ?: file.localPath?.let(::File)?.takeIf { it.isFile }?.readBytes()
            ?: error(AppText.string(R.string.attachment_read_failed))
        val descriptor =
            remoteDataSource.requestAttachmentSignature(
                roomId = roomId,
                partType = type.toWireName(),
                filename = file.fileName,
                contentType = file.mime,
                fileSize = plainBytes.size.toLong(),
                token = token,
            )
        checkAccount()
        if (!descriptor.success) {
            error(descriptor.message.ifBlank { AppText.string(R.string.g3_upload_sign_failed) })
        }
        val key =
            descriptor.key
                ?.takeIf { it.isNotBlank() }
                ?: descriptor.signature?.key?.takeIf { it.isNotBlank() }
                ?: error("上传签名响应缺少 key")
        val prepared =
            attachmentRouter.prepareUpload(
                roomId,
                key,
                file.fileName,
                file.mime ?: "application/octet-stream",
                plainBytes.size.toLong(),
                0,
                plainBytes,
            )
        val encrypted = prepared != null
        check(file.expectedUploadEncrypted == null || file.expectedUploadEncrypted == encrypted) { AppText.string(R.string.g3_attach_encrypt_mode_changed) }
        onProtectionKnown(encrypted)
        checkAccount()
        val uploadBytes = prepared?.ciphertext ?: plainBytes
        val legacyThrottle =
            com.redcode.im.androidapp.data.upload.ProgressThrottle { written, total ->
                uploadProgressHub?.report(messageId, written, total)
                onProgress(messageId, progressInRange(from = progressFrom, to = progressTo, written = written, total = total))
            }
        descriptor.signature?.let { signature ->
            remoteDataSource.uploadAttachmentBytesWithProgress(
                signature = signature,
                bytes = uploadBytes,
                contentType = file.mime,
            ) { written, total ->
                legacyThrottle.report(written, total)
            }
            checkAccount()
        }
        val commit = remoteDataSource.commitAttachmentUpload(roomId = roomId, key = key, fileSize = uploadBytes.size.toLong(), token = token)
        checkAccount()
        if (!commit.success) {
            error(commit.message.ifBlank { AppText.string(R.string.g3_attach_commit_failed) })
        }
        val actualSize = plainBytes.size.toLong()
        val cached = attachmentFileCache?.put(key = key, bytes = plainBytes, expectedSize = actualSize)
        checkAccount()
        return UploadedMainAttachment(
            key = key,
            localPath = file.localPath?.takeIf { File(it).isFile } ?: cached?.localPath ?: file.localPath,
            attachmentParts = prepared?.let { listOf(it.part) }.orEmpty(),
        )
    }

    private fun ChatMessage.withAttachment(transform: (MessageAttachment) -> MessageAttachment): ChatMessage =
        copy(
            parts =
                parts.map { part ->
                    part.attachment?.let { attachment -> part.copy(attachment = transform(attachment)) } ?: part
                },
        )

    private fun progressInRange(from: Float, to: Float, written: Long, total: Long): Float {
        val fraction = if (total <= 0L) 0f else written.toFloat() / total.toFloat()
        return from + (to - from) * fraction.coerceIn(0f, 1f)
    }

    override suspend fun downloadAndCacheAttachment(
        roomId: String,
        attachment: MessageAttachment,
        forceRefresh: Boolean,
    ): MessageAttachment {
        val isThumbnail = attachment.key == attachment.thumbnailKey ||
            Regex("^messages/[^/]+/thumbnails_").containsMatchIn(attachment.key)
        if (isThumbnail) check(attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) {
            "当前模式不支持明文缩略图"
        }
        val cache = attachmentFileCache ?: return attachment
        RedCodeChatTrace.append(
            "attachment room=$roomId stage=start key=${attachment.key} expected=${attachment.size} force=$forceRefresh",
        )
        return try {
            val cached =
                if (forceRefresh) {
                    null
                } else {
                    // 服务端 metadata 可能来自旧客户端；命中缓存时以文件自身存在性为准，
                    // 下载成功后才用实际字节数校验写入结果。
                    cache.get(key = attachment.key)?.let { entry ->
                        if (!isThumbnail || validatedThumbnails.contains(attachment.key)) {
                            entry
                        } else if (entry.size <= 1024 * 1024 && thumbnailValidator(File(entry.localPath).readBytes())) {
                            validatedThumbnails.add(attachment.key)
                            entry
                        } else {
                            validatedThumbnails.remove(attachment.key)
                            cache.remove(attachment.key)
                            null
                        }
                    }
                }
            val resolved =
                cached ?: run {
                    RedCodeChatTrace.append("attachment room=$roomId stage=cache-miss key=${attachment.key}")
                    val downloadUrl =
                        fetchAttachmentDownloadUrl(roomId = roomId, key = attachment.key)
                            ?: error(AppText.string(R.string.g3_attach_download_unavailable))
                    RedCodeChatTrace.append(
                        "attachment room=$roomId stage=download-url key=${attachment.key} endpoint=${RedCodeChatTrace.endpoint(downloadUrl)}",
                    )
                    val canStreamPlaintext = !isThumbnail && !attachmentRouter.encryptsUploads() && attachmentRouter.allowsPlaintextThumbnail()
                    if (canStreamPlaintext) {
                        val tempFile = cache.allocateTempFile()
                        try {
                            remoteDataSource.downloadAttachmentToFile(downloadUrl, tempFile)
                            RedCodeChatTrace.append(
                                "attachment room=$roomId stage=downloaded key=${attachment.key} bytes=${tempFile.length()} stream=true",
                            )
                            cache.putFile(key = attachment.key, source = tempFile, expectedSize = tempFile.length()).also {
                                RedCodeChatTrace.append(
                                    "attachment room=$roomId stage=cache-put key=${attachment.key} bytes=${it.size} stream=true",
                                )
                            }
                        } finally {
                            tempFile.delete()
                        }
                    } else {
                        val downloaded = remoteDataSource.downloadAttachmentBytes(downloadUrl)
                        if (isThumbnail && !thumbnailValidator(downloaded)) {
                            cache.remove(attachment.key)
                            error(AppText.string(R.string.g3_thumbnail_invalid_redownload))
                        }
                        RedCodeChatTrace.append(
                            "attachment room=$roomId stage=downloaded key=${attachment.key} bytes=${downloaded.size}",
                        )
                        val messageId =
                            localRepository.messages(roomId).first()
                                .firstOrNull { message -> message.parts.any { it.attachment?.key == attachment.key } }
                                ?.id
                        val bytes =
                            messageId?.let { attachmentRouter.decryptDownload(roomId, it, attachment.key, downloaded) }
                                ?: downloaded
                        RedCodeChatTrace.append(
                            "attachment room=$roomId stage=decrypted key=${attachment.key} message=${messageId ?: "none"} bytes=${bytes.size}",
                        )
                        cache.put(key = attachment.key, bytes = bytes, expectedSize = bytes.size.toLong()).also {
                            if (isThumbnail) validatedThumbnails.add(attachment.key)
                            RedCodeChatTrace.append(
                                "attachment room=$roomId stage=cache-put key=${attachment.key} bytes=${it.size}",
                            )
                        }
                    }
                }
            val updatedMessages =
                localRepository.messages(roomId).first()
                    .filter { message -> message.parts.any { it.attachment?.key == attachment.key } }
                    .map { message -> message.withAttachmentLocalPath(key = attachment.key, localPath = resolved.localPath) }
            if (updatedMessages.isNotEmpty()) {
                localRepository.replaceMessages(roomId = roomId, messages = updatedMessages)
            }
            RedCodeChatTrace.append(
                "attachment room=$roomId stage=room-path-updated key=${attachment.key} count=${updatedMessages.size} path=${resolved.localPath}",
            )
            attachment.copy(
                localPath = if (attachment.key == resolved.key) resolved.localPath else attachment.localPath,
                thumbnailLocalPath =
                    if (attachment.thumbnailKey == resolved.key) resolved.localPath else attachment.thumbnailLocalPath,
            )
        } catch (error: Throwable) {
            RedCodeChatTrace.append(
                "attachment room=$roomId stage=failed key=${attachment.key} error=${error.javaClass.simpleName}:${error.message}",
            )
            throw error
        }
    }

    override suspend fun resendMessage(messageId: String): ChatMessage? {
        val (failed, retryToken, clearGeneration) = reconciliationMutex.withLock {
            unknownAttachments[messageId]?.let {
                check(it.reconciliation != null) { AppText.string(R.string.g3_attach_state_unconfirmed) }
            }
            val failed = localRepository.findMessage(messageId)?.takeIf {
                it.status == MessageStatus.Failed || it.status == MessageStatus.Interrupted
            } ?: return null
            val retrySession = session.value ?: error(AppText.string(R.string.g3_login_first))
            check(failed.senderId == retrySession.user.id) { "This message belongs to a different account" }
            val retryToken = retrySession.tokens.accessToken.takeIf { it.isNotBlank() } ?: error(AppText.string(R.string.g3_login_first))
            if (!localRepository.claimMessageRetry(messageId, failed.status)) return null
            Triple(failed, retryToken, attachmentClearGeneration)
        }
        try {
            failed.parts
                .firstOrNull { part ->
                    part.type != MessagePartType.Text &&
                        part.attachment?.key?.startsWith("local/") == true
                }
                ?.let { part -> return resendAttachmentUpload(failed, part, retryToken, clearGeneration) }
            return sendPending(
                failed.copy(status = MessageStatus.Pending, createdAt = Instant.now()),
                quotedMessageId = failed.quotedMessage?.id,
                retry = true,
                requestToken = retryToken,
                requestAccountId = failed.senderId,
                requestClearGeneration = clearGeneration,
            )
        } catch (error: Throwable) {
            // Keep the original record and its ambiguity when retry cannot complete.
            if (attachmentClearGeneration != clearGeneration) throw error
            withContext(NonCancellable) {
                localRepository.withRoomWriteLock(failed.roomId) {
                    reconciliationMutex.withLock {
                        if (attachmentClearGeneration == clearGeneration) {
                            val current = localRepository.findMessageLocked(messageId)
                            val protection = current?.parts?.firstOrNull { it.type != MessagePartType.Text }?.attachment?.uploadProtection
                            val restored = failed.withAttachment { attachment ->
                                if (attachment.uploadProtection == AttachmentUploadProtection.NotStarted && protection != null) {
                                    attachment.copy(uploadProtection = protection)
                                } else {
                                    attachment
                                }
                            }
                            localRepository.restoreRetryRecordLocked(restored)
                        }
                    }
                }
            }
            throw error
        }
    }

    private suspend fun resendAttachmentUpload(failed: ChatMessage, part: MessagePart, token: String, clearGeneration: Long): ChatMessage? {
        val attachment = part.attachment ?: return null
        check(attachment.uploadProtection != null) { AppText.string(R.string.g3_retry_attach_protection_unknown) }
        val localPath = attachment.localPath?.takeIf { it.isNotBlank() }
            ?: error("Attachment file is unavailable; select it again")
        val localFile = File(localPath)
        check(localFile.isFile && localFile.length() > 0L) { "Attachment file is unavailable; select it again" }
        val thumbnail =
            attachment.thumbnailLocalPath
                ?.takeIf { it.isNotBlank() }
                ?.let { path ->
                    val thumbnailFile = File(path)
                    if (!thumbnailFile.isFile || thumbnailFile.length() == 0L) {
                        null
                    } else {
                        VideoThumbnailPayload(
                            bytes = thumbnailFile.readBytes(),
                            fileName = "cover.jpg",
                            mime = "image/jpeg",
                            localPath = path,
                        )
                    }
                }
        return uploadAttachment(
            roomId = failed.roomId,
            senderId = failed.senderId,
            senderName = failed.senderName,
            file =
                AttachmentUploadPayload(
                    sourceFile = localFile,
                    fileName = attachment.name ?: localFile.name,
                    mime = attachment.mime,
                    size = localFile.length(),
                    width = attachment.width,
                    height = attachment.height,
                    durationMs = attachment.durationMs,
                    localPath = localPath,
                    videoThumbnail = thumbnail,
                    thumbnailKey = attachment.thumbnailKey,
                    expectedUploadEncrypted = when (attachment.uploadProtection) {
                        AttachmentUploadProtection.Encrypted -> true
                        AttachmentUploadProtection.Plaintext -> false
                        else -> null
                    },
                ),
            type = part.type,
            text = failed.visibleText().takeIf { it.isNotBlank() },
            quotedMessageId = failed.quotedMessage?.id,
            onProgress = { _, _ -> },
            originalMessage = failed,
            requestToken = token,
            requestClearGeneration = clearGeneration,
        )
    }

    override suspend fun markRead(roomId: String) {
        // 水位线已读：报最新一条他人消息（服务端按“读到这条为止”处理），不报自己的消息。
        val latest = ReadWatermark.reportTarget(localRepository.messages(roomId).first(), session.value?.user?.id)
        if (latest == null) {
            // 会话里只有自己的消息：没有可读的他人消息，只清本地未读；手动“标为未读”另行取消。
            if (localRepository.findSummary(roomId)?.markedUnread == true) markChatRead(roomId) else localRepository.markRead(roomId)
            return
        }
        remoteDataSource.markMessagesRead(roomId = roomId, messageId = latest.id, token = requireToken())
        localRepository.markRead(roomId)
    }

    override suspend fun markReadUpTo(roomId: String, message: ChatMessage) {
        if (message.roomId != roomId || !ReadWatermark.isReadable(message, session.value?.user?.id)) return
        val token = requireToken()
        val before = localRepository.findSummary(roomId)
        val previous = before?.unreadCount ?: 0
        val remaining =
            ReadWatermark.remainingUnreadAfter(
                messages = localRepository.messages(roomId).first(),
                target = message,
                currentUserId = session.value?.user?.id,
                previousUnread = previous,
            )
        // 先写本地估算，再上报：服务端在响应前就广播本人 `message_read`（带准确的 `unread_count`），
        // 事件晚于本地写入到达才能覆盖估算值（复核 #2）。上报失败时把未读与“标为未读”恢复原样（仍是本次写入的值时）。
        val hasStaleMentions =
            remaining == 0 && before != null && (before.unreadMentionCount > 0 || before.firstUnreadMentionMessageId != null)
        if (remaining != previous || before?.markedUnread == true || hasStaleMentions) {
            localRepository.applyPartialRead(roomId = roomId, unreadCount = remaining)
        }
        // 024：水位推进后未读 @ 随之下降（remaining 为 0 时 applyPartialRead 已整体清零）。
        if (remaining > 0) localRepository.recomputeMentionsAfterRead(roomId, message.createdAt, message.id, session.value?.user?.id)
        try {
            remoteDataSource.markMessagesRead(roomId = roomId, messageId = message.id, token = token)
        } catch (error: Throwable) {
            val now = localRepository.findSummary(roomId)
            if (before != null && now != null && now.unreadCount == remaining) {
                localRepository.updateUnreadCount(roomId = roomId, unreadCount = before.unreadCount)
                localRepository.updateMentions(roomId = roomId, count = before.unreadMentionCount, firstMessageId = before.firstUnreadMentionMessageId)
                if (before.markedUnread) localRepository.updateMarkedUnread(roomId = roomId, marked = true)
            }
            throw error
        }
    }

    override suspend fun fetchReadPosition(roomId: String): ChatReadPosition? {
        val accountId = session.value?.user?.id
        val count = remoteDataSource.fetchUnreadCount(roomId = roomId, token = requireToken())
        ensureRecoveryAccount(accountId)
        localRepository.updateUnreadCount(roomId = roomId, unreadCount = count.unreadCount)
        return ChatReadPosition(
            unreadCount = count.unreadCount.coerceAtLeast(0),
            lastReadAt = count.lastReadInstant,
            lastReadMessageId = count.lastReadMessageId,
        )
    }

    override suspend fun setChatPinned(roomId: String, pinned: Boolean) {
        remoteDataSource.pinRoom(roomId = roomId, pinned = pinned, token = requireToken())
        localRepository.updateSummary(roomId) { it.copy(isPinned = pinned) }
    }

    override suspend fun setChatMuted(roomId: String, muted: Boolean) {
        remoteDataSource.updateNotificationSettings(roomId = roomId, notificationSettings = if (muted) 2 else 0, token = requireToken())
        localRepository.updateSummary(roomId) { it.copy(isMuted = muted, mutedUntil = null) }
    }

    /** 019 FR-020：定时静音；本地摘要写入服务端返回的到期时间（永久为 null）。 */
    override suspend fun muteChat(roomId: String, durationSeconds: Long?) {
        val mutedUntil = remoteDataSource.muteRoom(roomId = roomId, muteDurationSeconds = durationSeconds, token = requireToken())
        localRepository.updateSummary(roomId) {
            it.copy(isMuted = true, notificationMode = ChatNotificationMode.Muted, mutedUntil = mutedUntil)
        }
    }

    override suspend fun setNotificationMode(roomId: String, mode: ChatNotificationMode) {
        remoteDataSource.updateNotificationSettings(roomId = roomId, notificationSettings = mode.wireValue, token = requireToken())
        localRepository.updateSummary(roomId) {
            it.copy(
                notificationMode = mode,
                isMuted = mode == ChatNotificationMode.Muted,
            )
        }
    }

    override suspend fun deleteMessage(roomId: String, messageId: String): ChatMessage {
        val deleted =
            localRepository.withRoomWriteLock(roomId) {
                remoteDataSource
                    .deleteMessage(roomId = roomId, messageId = messageId, token = requireToken())
                    .toDomain()
                    .also { upsertIfCachedLocked(it) }
            }
        refreshChats()
        return deleted
    }

    override suspend fun recallMessageAsManager(roomId: String, messageId: String): ChatMessage {
        val deleted =
            localRepository.withRoomWriteLock(roomId) {
                remoteDataSource
                    .deleteMessage(roomId = roomId, messageId = messageId, token = requireToken())
                    .toDomain()
                    .copy(recalledByAdmin = true)
                    .also { upsertIfCachedLocked(it) }
            }
        refreshChats()
        return deleted
    }

    override suspend fun editMessage(roomId: String, messageId: String, content: String): ChatMessage =
        editMessage(roomId, messageId, content, originalText = null)

    override suspend fun editMessage(roomId: String, messageId: String, content: String, originalText: String?): ChatMessage {
        val normalized = content.trim()
        require(normalized.isNotBlank()) { AppText.string(R.string.g3_message_content_empty) }
        return localRepository.withRoomWriteLock(roomId) {
            val cached = localRepository.findMessageLocked(messageId)
            remoteDataSource
                .editMessage(roomId = roomId, messageId = messageId, content = normalized, token = requireToken(), originalText = originalText)
                .let { incoming -> incomingResolver.resolve(incoming, E2eeMessageSource.History, cached) }
                .also { if (cached != null) localRepository.upsertMessageLocked(it) }
        }
    }

    override suspend fun setMessagePinned(roomId: String, messageId: String, pinned: Boolean): ChatMessage? {
        return localRepository.withRoomWriteLock(roomId) {
            val cached = localRepository.findMessageLocked(messageId)
            val updated =
                remoteDataSource
                    .pinMessage(roomId = roomId, messageId = messageId, pinned = pinned, token = requireToken())
                    ?.let { incoming -> incomingResolver.resolve(incoming, E2eeMessageSource.History, cached) }
            if (updated != null) {
                // 置顶列表/上下文窗口中的消息可能不在本地连续历史里：只更新已缓存的消息，不插入孤立消息。
                if (cached != null) localRepository.upsertMessageLocked(updated)
            } else {
                localRepository.updateMessagePinLocked(
                    roomId = roomId,
                    messageId = messageId,
                    pinned = false,
                    pinnedAt = null,
                    pinnedBy = null,
                )
            }
            updated ?: localRepository.findMessageLocked(messageId)
        }
    }

    override suspend fun setReaction(
        roomId: String,
        messageId: String,
        reactionKey: String,
        selected: Boolean,
    ): List<MessageReactionSummary> {
        return localRepository.withRoomWriteLock(roomId) {
            val reactions =
                if (selected) {
                    remoteDataSource.addReaction(roomId = roomId, messageId = messageId, reactionKey = reactionKey, token = requireToken())
                } else {
                    remoteDataSource.removeReaction(roomId = roomId, messageId = messageId, reactionKey = reactionKey, token = requireToken())
                }
            localRepository.updateMessageReactionsLocked(roomId, messageId, reactions)
            reactions
        }
    }

    override suspend fun refreshMessageReactions(roomId: String, messageId: String) {
        if (localRepository.findMessage(messageId)?.roomId != roomId) return
        val accountId = session.value?.user?.id ?: return
        val reactions = remoteDataSource.fetchReactions(roomId = roomId, messageId = messageId, token = requireToken()) ?: return
        // 请求期间切换了账号：不把上一账号的结果写进当前缓存。
        if (session.value?.user?.id != accountId) return
        localRepository.withRoomWriteLock(roomId) {
            if (localRepository.findMessageLocked(messageId) != null) {
                localRepository.updateMessageReactionsLocked(roomId, messageId, reactions)
            }
        }
    }

    override suspend fun setChatArchived(roomId: String, archived: Boolean) {
        val token = requireToken()
        if (archived) {
            remoteDataSource.archiveChat(roomId = roomId, token = token)
            localRepository.archiveSummary(roomId)
        } else {
            remoteDataSource.restoreChat(roomId = roomId, token = token)
            refreshChats()
        }
    }

    override val archivedChats: Flow<List<ChatSummary>> = localRepository.archivedChats

    override suspend fun deleteChat(roomId: String) {
        remoteDataSource.archiveChat(roomId = roomId, token = requireToken())
        localRepository.removeSummary(roomId)
    }

    override suspend fun hideMessages(roomId: String, messageIds: List<String>): MessageBatchResult {
        val ids = messageIds.distinct()
        val localOnly = ids.filter { it.startsWith("local-") }
        val remoteIds = ids - localOnly.toSet()
        val removed = localOnly.toMutableList()
        var failed = 0
        var lastError: Throwable? = null
        val api = deletionApi
        if (api == null) {
            removed += remoteIds
        } else {
            for (chunk in remoteIds.chunked(MessageDeletionEndpoints.MAX_BATCH)) {
                try {
                    val result = api.hide(roomId = roomId, messageIds = chunk, token = requireToken())
                    // 跳过的是服务端不存在 / 不属于本房间的消息：本地同样移除。
                    removed += result.hiddenIds + result.skippedIds
                } catch (cancelled: kotlinx.coroutines.CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    if (error.isMessageRuntimeConflict()) {
                        // relay_only：服务端不保存消息，只做本地删除。
                        removed += chunk
                    } else {
                        failed += chunk.size
                        lastError = error
                    }
                }
            }
        }
        if (removed.isEmpty()) lastError?.let { throw it }
        localRepository.removeMessages(roomId, removed.distinct())
        runCatchingCancellable { refreshChats() }
        return MessageBatchResult(succeededIds = removed.distinct(), failedCount = failed)
    }

    override suspend fun recallMessages(roomId: String, messageIds: List<String>): MessageBatchResult {
        val ids = messageIds.distinct().filterNot { it.startsWith("local-") }
        if (ids.isEmpty()) return MessageBatchResult(emptyList(), messageIds.size)
        val currentUserId = session.value?.user?.id
        val recalled = mutableListOf<String>()
        var failed = 0
        var lastError: Throwable? = null
        val api = deletionApi
        for (chunk in ids.chunked(MessageDeletionEndpoints.MAX_BATCH)) {
            var oneByOne = api == null || chunk.size == 1
            if (!oneByOne) {
                try {
                    val result = api!!.recallBatch(roomId = roomId, messageIds = chunk, token = requireToken())
                    recalled += result.recalledIds
                    failed += result.skipped.count { it.reason != "already_deleted" }
                } catch (cancelled: kotlinx.coroutines.CancellationException) {
                    throw cancelled
                } catch (error: Exception) {
                    if (error.isEndpointMissing()) {
                        oneByOne = true
                    } else {
                        failed += chunk.size
                        lastError = error
                    }
                }
            }
            if (oneByOne) {
                for (id in chunk) {
                    try {
                        remoteDataSource.deleteMessage(roomId = roomId, messageId = id, token = requireToken())
                        recalled += id
                    } catch (cancelled: kotlinx.coroutines.CancellationException) {
                        throw cancelled
                    } catch (error: Exception) {
                        failed += 1
                        lastError = error
                    }
                }
            }
        }
        if (recalled.isEmpty()) lastError?.let { throw it }
        // 开通 `msg.view_recalled` 时本地保留撤回前的原文（服务端列表同样按权益返回）；管理员撤回不保留。
        val retain = entitlements().viewRecalled
        for (id in recalled) {
            val cached = localRepository.findMessage(id)
            val byAdmin = cached != null && currentUserId != null && cached.senderId != currentUserId
            localRepository.markMessageRecalled(
                roomId = roomId,
                messageId = id,
                reason = if (byAdmin) MessageDeletedReason.ADMIN_RECALL else MessageDeletedReason.RECALL,
                retain = retain,
            )
        }
        runCatchingCancellable { refreshChats() }
        return MessageBatchResult(succeededIds = recalled, failedCount = failed)
    }

    override suspend fun deleteChat(roomId: String, mode: DeleteChatMode) {
        val api = deletionApi ?: return deleteChat(roomId)
        try {
            val result =
                api.deleteChat(
                    roomId = roomId,
                    request = DeleteChatRequest(forBoth = mode == DeleteChatMode.ForBoth, leaveGroup = mode == DeleteChatMode.LeaveGroup),
                    token = requireToken(),
                )
            if (result.leftGroup) {
                localRepository.removeRoom(roomId)
            } else {
                localRepository.applyChatDeleted(roomId, result.deletedAtInstant ?: java.time.Instant.now())
            }
        } catch (cancelled: kotlinx.coroutines.CancellationException) {
            throw cancelled
        } catch (error: Exception) {
            when {
                // relay_only：服务端不保存历史，本地删除即可（退群由调用方另走退群接口）。
                error.isMessageRuntimeConflict() && mode != DeleteChatMode.LeaveGroup -> localRepository.removeRoom(roomId)
                // 旧服务端没有删除聊天接口：退回旧行为（从列表移除，历史不删）。
                error.isEndpointMissing() && mode == DeleteChatMode.OnlyMe -> deleteChat(roomId)
                else -> throw error
            }
        }
    }

    override suspend fun refreshArchivedChats() {
        val api = deletionApi ?: return
        val accountId = session.value?.user?.id
        val remote =
            try {
                api.archivedChats(requireToken())
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                // 旧服务端没有已归档接口：保留本机记录。
                if (error.isEndpointMissing()) return else throw error
            }
        ensureRecoveryAccount(accountId)
        localRepository.replaceArchivedSummaries(remote.map { it.toDomain() })
        applyHistoryCutoffs(remote)
    }

    override suspend fun fetchPeerEvents(roomId: String): PeerEventsResponse? {
        val api = deletionApi ?: return null
        if (!entitlements().peerHistoryView) return null
        return try {
            api.peerEvents(roomId, requireToken())
        } catch (cancelled: kotlinx.coroutines.CancellationException) {
            throw cancelled
        } catch (_: Exception) {
            null
        }
    }

    override val chatFolders: Flow<List<ChatFolder>> = folderState

    override val chatFolderLimit: Flow<Int> = folderLimit

    override suspend fun applyChatFolderChanges(changes: List<ChatFolder>) {
        if (changes.isEmpty()) return
        foldersMutex.withLock { folderState.value = mergeChatFolders(current = folderState.value, incoming = changes, full = false) }
    }

    override suspend fun replaceChatFolders(folders: List<ChatFolder>) {
        foldersMutex.withLock { folderState.value = mergeChatFolders(current = emptyList(), incoming = folders, full = true) }
    }

    override val chatV4ApiSupported: Flow<Boolean?> = v4ApiSupported

    override suspend fun refreshChatFolders() {
        val accountId = session.value?.user?.id ?: return
        val token = requireToken()
        foldersMutex.withLock {
            if (foldersAccountId != accountId) {
                // 换账号：上一个账号的分组与增量游标都作废。
                foldersAccountId = accountId
                foldersSince = null
                folderState.value = emptyList()
            }
            val since = foldersSince
            val response = remoteDataSource.fetchChatFolders(token = token, since = since)
            if (session.value?.user?.id != accountId) return
            if (response == null) {
                // v3 服务端没有分组接口：只显示内置分组，并据此隐藏“标为未读”。
                v4ApiSupported.value = false
                folderState.value = emptyList()
                foldersSince = null
                return
            }
            v4ApiSupported.value = true
            response.maxFolders?.takeIf { it > 0 }?.let { folderLimit.value = it }
            folderState.value =
                mergeChatFolders(
                    current = folderState.value,
                    incoming = response.folders.map { it.toDomain() },
                    full = since == null,
                )
            // 没有 server_time（不应出现）时下次仍做全量，避免漏同步。
            foldersSince = response.serverTime?.takeIf { it.isNotBlank() }
        }
    }

    override suspend fun setChatMarkedUnread(roomId: String, marked: Boolean) {
        try {
            remoteDataSource.setRoomMarkedUnread(roomId = roomId, marked = marked, token = requireToken())
        } catch (error: NetworkFailure) {
            if (error.isMissingRoute()) v4ApiSupported.value = false
            throw error
        } catch (error: UnsupportedOperationException) {
            v4ApiSupported.value = false
            throw error
        }
        v4ApiSupported.value = true
        localRepository.updateMarkedUnread(roomId = roomId, marked = marked)
    }

    override suspend fun markChatRead(roomId: String) {
        val summary = localRepository.findSummary(roomId)
        val currentUserId = session.value?.user?.id
        // 优先本地最新一条他人消息；本地没有缓存时用会话最后一条（可能是自己的消息，服务端按水位处理仍等价于全部已读）。
        val target =
            ReadWatermark.reportTarget(localRepository.messages(roomId).first(), currentUserId)?.id
                ?: summary?.lastMessageId?.takeIf { it.isApiUuid() }
        if (target == null) {
            // 没有可上报的消息（空会话）：只可能是手动标记，直接取消。
            if (summary?.markedUnread == true) setChatMarkedUnread(roomId = roomId, marked = false)
            return
        }
        try {
            remoteDataSource.markMessagesRead(roomId = roomId, messageId = target, token = requireToken())
        } catch (error: CancellationException) {
            throw error
        } catch (error: Exception) {
            // 已读接口不可用（如 relay_only 运行时）但只是手动标记：退回显式取消标记。
            if (summary?.markedUnread == true && summary.unreadCount == 0) {
                setChatMarkedUnread(roomId = roomId, marked = false)
                return
            }
            throw error
        }
        localRepository.markRead(roomId)
    }

    override suspend fun markAllChatsRead() {
        if (remoteDataSource.markAllRoomsRead(token = requireToken())) {
            v4ApiSupported.value = true
            localRepository.markAllRead()
            return
        }
        // v3 服务端没有“全部已读”接口：逐个会话上报已读，个别失败不影响其余，最后抛出第一个错误。
        v4ApiSupported.value = false
        var firstFailure: Exception? = null
        localRepository.chats.first().filter { it.hasUnreadMark }.forEach { chat ->
            try {
                markChatRead(chat.roomId)
            } catch (error: CancellationException) {
                throw error
            } catch (error: Exception) {
                if (firstFailure == null) firstFailure = error
            }
        }
        firstFailure?.let { throw it }
    }

    override suspend fun clearMessages(roomId: String): Long {
        val deletedCount = remoteDataSource.clearMessages(roomId = roomId, token = requireToken())
        localRepository.clearMessages(roomId)
        refreshChats()
        return deletedCount
    }

    override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage {
        val incoming =
            remoteDataSource.forwardMessage(
                targetRoomId = targetRoomId,
                originalMessageId = originalMessageId,
                token = requireToken(),
            )
        val cached = localRepository.findMessage(incoming.id)
        val forwarded = incomingResolver.resolve(incoming, E2eeMessageSource.History, cached)
        localRepository.upsertMessage(forwarded)
        refreshChats()
        return forwarded
    }

    override suspend fun fetchMessageReads(roomId: String, messageId: String): List<MessageReadInfo> =
        remoteDataSource.fetchMessageReads(roomId = roomId, messageId = messageId, token = requireToken())

    override suspend fun fetchMessageReadList(roomId: String, messageId: String): com.redcode.im.androidapp.core.model.MessageReadList =
        remoteDataSource.fetchMessageReadList(roomId = roomId, messageId = messageId, token = requireToken())

    override suspend fun favoriteMessage(roomId: String, messageId: String, favorite: Boolean) {
        remoteDataSource.favoriteMessage(roomId = roomId, messageId = messageId, favorite = favorite, token = requireToken())
    }

    override suspend fun fetchFavorites(limit: Int, offset: Int): List<FavoriteMessage> =
        remoteDataSource.fetchFavorites(limit = limit, offset = offset, token = requireToken())

    override suspend fun searchMessagesGlobal(query: String, roomId: String?, limit: Int): List<GlobalMessageSearchResult> {
        val normalized = query.trim()
        if (normalized.isBlank()) return emptyList()
        return remoteDataSource.searchMessagesGlobal(
            query = normalized,
            roomId = roomId,
            limit = limit.coerceIn(1, 100),
            offset = 0,
            token = requireToken(),
        )
    }

    override suspend fun searchSuggestions(prefix: String): List<String> {
        val normalized = prefix.trim()
        if (normalized.length < 2) return emptyList()
        return remoteDataSource.searchSuggestions(prefix = normalized, token = requireToken())
    }

    override suspend fun fetchTrendingKeywords(): List<TrendingKeyword> =
        remoteDataSource.fetchTrendingKeywords(token = requireToken())

    override suspend fun clearLocalState() {
        seqCatchUp.cancelAll()
        seqSyncUnsupportedAtMs = null
        latestSeqHints.clear()
        seqFailures.clear()
        unrecoverablePlaceholders.clear()
        reconciliationMutex.withLock {
            attachmentClearGeneration++
            localRepository.clear()
            unknownAttachments.clear()
        }
        foldersMutex.withLock {
            foldersAccountId = null
            foldersSince = null
            folderState.value = emptyList()
            v4ApiSupported.value = null
        }
    }

    override suspend fun reconcilePendingAttachment(roomId: String, senderId: String, messageId: String): PendingAttachmentReconciliation {
        kotlinx.coroutines.currentCoroutineContext().ensureActive()
        return localRepository.withRoomWriteLock(roomId) {
            reconciliationMutex.withLock {
                val unknown = unknownAttachments[messageId] ?: error("附件交接状态不可核对")
                val expected = unknown.message
                check(expected.roomId == roomId && expected.senderId == senderId && session.value === unknown.session) { "附件所属会话已变化" }
                unknown.reconciliation?.let { return@withLock it }
                withContext(NonCancellable) {
                    val stored = localRepository.findMessageLocked(messageId)
                    check(session.value === unknown.session) { "附件所属会话已变化" }
                    checkNotNull(stored) { "无法确认附件待发送记录是否曾接管" }
                    check(stored.roomId == roomId && stored.senderId == senderId &&
                        stored.parts.map { it.attachment?.let { attachment -> attachment.localPath to attachment.thumbnailLocalPath } } ==
                        expected.parts.map { it.attachment?.let { attachment -> attachment.localPath to attachment.thumbnailLocalPath } }) {
                        "附件待发送记录不匹配"
                    }
                    check(stored.status == MessageStatus.Pending) { "附件待发送状态已变化" }
                    check(localRepository.updatePendingMessageStatus(stored, MessageStatus.Interrupted)) { "附件待发送状态已变化" }
                    val result = PendingAttachmentReconciliation.Accepted
                    unknown.reconciliation = result
                    check(session.value === unknown.session) { "附件所属会话已变化" }
                    result
                }
            }
        }
    }

    private suspend fun sendPending(
        pending: ChatMessage,
        quotedMessageId: String?,
        retry: Boolean,
        attachmentParts: List<E2eeAttachmentPart> = emptyList(),
        requestToken: String = requireToken(),
        requestAccountId: String? = null,
        requestClearGeneration: Long? = null,
    ): ChatMessage {
        suspend fun checkRequest() {
            kotlinx.coroutines.currentCoroutineContext().ensureActive()
            requestAccountId?.let { checkRetryAccount(it) }
            if (requestClearGeneration != null && attachmentClearGeneration != requestClearGeneration) {
                throw kotlinx.coroutines.CancellationException(AppText.string(R.string.g3_attach_local_cleared))
            }
        }
        // 016 P4：键由待发消息 ID 确定性得出，自动重试、手动重发与重启恢复都复用同一个。
        val idempotencyKey = com.redcode.im.androidapp.data.chat.MessageSendIdempotency.keyFor(pending.id)
        return runCatching {
            checkRequest()
            val linkPreviewPart = pending.linkPreviewSendPart()
            if (pending.parts.isEmpty() || linkPreviewPart != null) {
                val peerUserId = localRepository.chats.first().firstOrNull { it.roomId == pending.roomId }?.friendUserId
                checkRequest()
                val encryptedId = outgoingRouter.send(pending.roomId, peerUserId, pending.text, retry, quotedMessageId)
                checkRequest()
                if (encryptedId != null) {
                    // E2EE 会话不带链接预览（服务端看不到明文）。
                    pending.copy(id = encryptedId, status = MessageStatus.Sent, parts = emptyList()).also {
                        incomingResolver.rememberResolved(it, requestAccountId)
                    }
                } else if (linkPreviewPart != null) {
                    sendRetryPolicy.run(beforeAttempt = ::checkRequest) {
                        remoteDataSource.sendRichMessage(
                            roomId = pending.roomId,
                            content = null,
                            parts = listOf(linkPreviewPart),
                            token = requestToken,
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                } else {
                    sendRetryPolicy.run(beforeAttempt = ::checkRequest) {
                        remoteDataSource.sendTextMessage(
                            roomId = pending.roomId,
                            content = pending.text,
                            token = requestToken,
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                }
            } else {
                val peerUserId = localRepository.chats.first().firstOrNull { it.roomId == pending.roomId }?.friendUserId
                checkRequest()
                val pendingContent =
                    pending.parts.firstOrNull { it.type == MessagePartType.Text }?.text
                        ?: pending.text.takeIf { it.isNotBlank() }
                val encryptedId =
                    attachmentRouter.send(
                        pending.roomId,
                        peerUserId,
                        attachmentParts,
                        pendingContent,
                        retry,
                        quotedMessageId,
                        pending.parts.filter { it.type != MessagePartType.Text }.map { it.attachment?.key.orEmpty() },
                    )
                checkRequest()
                if (attachmentParts.isNotEmpty() && encryptedId == null) {
                    throw IllegalStateException("E2EE 附件发送期间 runtime 已变化")
                }
                if (retry && encryptedId == null && pending.parts.any { it.type != MessagePartType.Text && it.attachment?.uploadProtection != AttachmentUploadProtection.Plaintext }) {
                    throw IllegalStateException("无法确认待重试附件为明文，不能发送普通附件引用")
                }
                if (encryptedId != null) {
                    pending.copy(id = encryptedId, status = MessageStatus.Sent).also {
                        incomingResolver.rememberResolved(it, requestAccountId)
                    }
                } else {
                    checkRequest()
                    val sendParts = pending.parts.filterNot { it.type == MessagePartType.Text }.let { parts ->
                        if (parts.none { it.attachment?.thumbnailKey != null } ||
                            attachmentRouter.allowsPlaintextThumbnail() && plaintextThumbnailMode()) parts
                        else parts.map { part -> part.copy(attachment = part.attachment?.copy(thumbnailKey = null)) }
                    }
                    sendRetryPolicy.run(beforeAttempt = ::checkRequest) {
                        remoteDataSource.sendRichMessage(
                            roomId = pending.roomId,
                            content = pendingContent,
                            parts = sendParts,
                            token = requestToken,
                            quotedMessageId = quotedMessageId,
                            idempotencyKey = idempotencyKey,
                            originalText = pending.originalText,
                        )
                    }.toDomain()
                }
            }
                .withAttachmentLocalPathsFrom(pending)
                // HTTP 响应带发送人原文（新服务端）；旧服务端忽略该字段时沿用待发记录里的，保证发送后气泡不丢原文。
                .let { sent -> if (sent.originalText == null && pending.originalText != null && !sent.isDeleted) sent.copy(originalText = pending.originalText) else sent }
        }.fold(
            onSuccess = { sent ->
                if (requestClearGeneration == null) {
                    requestAccountId?.let { checkRetryAccount(it) }
                    localRepository.removeMessage(pending.id)
                    localRepository.applyIncomingMessage(sent, currentUserId = pending.senderId)
                    refreshChats()
                } else {
                    localRepository.withRoomWriteLock(pending.roomId) {
                        reconciliationMutex.withLock {
                            requestAccountId?.let { checkRetryAccount(it) }
                            if (attachmentClearGeneration != requestClearGeneration) throw kotlinx.coroutines.CancellationException(AppText.string(R.string.g3_attach_local_cleared))
                            localRepository.removeMessage(pending.id)
                            localRepository.applyIncomingMessageLocked(sent, currentUserId = pending.senderId)
                        }
                    }
                    requestAccountId?.let { checkRetryAccount(it) }
                    if (attachmentClearGeneration != requestClearGeneration) throw kotlinx.coroutines.CancellationException(AppText.string(R.string.g3_attach_local_cleared))
                    val remoteSummaries = remoteDataSource.fetchChats(requireToken())
                    val summaries = remoteSummaries.map { it.toDomain() }
                        .sortedWith(compareByDescending<ChatSummary> { it.isPinned }.thenByDescending { it.updatedAt })
                    reconciliationMutex.withLock {
                        requestAccountId?.let { checkRetryAccount(it) }
                        if (attachmentClearGeneration != requestClearGeneration) throw kotlinx.coroutines.CancellationException(AppText.string(R.string.g3_attach_local_cleared))
                        localRepository.replaceSummaries(summaries)
                    }
                    applyHistoryCutoffs(remoteSummaries)
                }
                sent
            },
            onFailure = { error ->
                if (requestAccountId == null) {
                    localRepository.updateMessageStatus(messageId = pending.id, status = MessageStatus.Failed)
                }
                throw error
            },
        )
    }

    private fun requireToken(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw IllegalStateException(AppText.string(R.string.g3_login_first))

    private fun checkRetryAccount(userId: String) {
        check(session.value?.user?.id == userId) { AppText.string(R.string.g3_resend_session_changed) }
    }

    /** 只更新已缓存的消息；未缓存（上下文窗口/置顶列表来源）的消息不写入，避免在连续历史中制造缺口。 */
    private suspend fun upsertIfCachedLocked(message: ChatMessage) {
        if (localRepository.findMessageLocked(message.id) != null) localRepository.upsertMessageLocked(message)
    }

    private fun ChatMessage.withCachedFieldsFrom(cached: ChatMessage?): ChatMessage {
        if (cached == null) return this
        val withReactions =
            if (reactions.isEmpty() && cached.reactions.isNotEmpty()) copy(reactions = cached.reactions) else this
        val withAdminFlag =
            if (withReactions.isDeleted && cached.isDeleted && cached.recalledByAdmin && !withReactions.recalledByAdmin) {
                withReactions.copy(recalledByAdmin = true)
            } else {
                withReactions
            }
        val withReason =
            if (withAdminFlag.isDeleted && withAdminFlag.deletedReason == null && cached.isDeleted && cached.deletedReason != null) {
                withAdminFlag.copy(deletedReason = cached.deletedReason)
            } else {
                withAdminFlag
            }
        val withRead =
            if (cached.readByOthers && !withReason.readByOthers) withReason.copy(readByOthers = true) else withReason
        val withSeq =
            if (withRead.roomSeq == null && cached.roomSeq != null) withRead.copy(roomSeq = cached.roomSeq) else withRead
        return withSeq.withAttachmentLocalPathsFrom(cached)
    }

    private fun List<MessagePart>.normalizedForSend(text: String): List<MessagePart> {
        val normalized = mutableListOf<MessagePart>()
        if (text.isNotBlank()) {
            normalized += MessagePart(position = 0, type = MessagePartType.Text, text = text)
        }
        filter { it.type != MessagePartType.Text && it.attachment?.key?.isNotBlank() == true }
            .forEach { part ->
                normalized += part.copy(position = normalized.size)
            }
        return normalized
    }

    private fun AttachmentUploadPayload.toMessagePart(type: MessagePartType, key: String, localPath: String? = null): MessagePart =
        MessagePart(
            position = 0,
            type = type,
            attachment =
                MessageAttachment(
                    key = key,
                    name = fileName,
                    mime = mime,
                    size = size,
                    width = width,
                    height = height,
                    durationMs = durationMs,
                    thumbnailKey = thumbnailKey,
                    localPath = localPath,
                    thumbnailLocalPath = videoThumbnail?.localPath,
                ),
        )

    private fun ChatMessage.toQuote(): com.redcode.im.androidapp.core.model.ChatMessageQuote =
        com.redcode.im.androidapp.core.model.ChatMessageQuote(
            id = id,
            roomId = roomId,
            senderId = senderId,
            senderName = senderName,
            text = if (isUnsupported) com.redcode.im.androidapp.core.model.MessageCompatibility.unsupportedText() else com.redcode.im.androidapp.core.model.quoteSourceText(text, parts),
            createdAt = createdAt,
            isDeleted = isDeleted,
        )
}
