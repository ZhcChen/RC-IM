package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import com.redcode.im.androidapp.feature.chat.v4.V4AttachSheet
import com.redcode.im.androidapp.feature.chat.v4.V4ChatChip
import com.redcode.im.androidapp.feature.chat.v4.V4ChatConfirm
import com.redcode.im.androidapp.feature.chat.v4.V4ChatLinearProgress
import com.redcode.im.androidapp.feature.chat.v4.V4ChatToast
import com.redcode.im.androidapp.feature.chat.v4.V4CircleIconButton
import com.redcode.im.androidapp.feature.chat.v4.V4ComposerContextBar
import com.redcode.im.androidapp.feature.chat.v4.v4FileKindLabel
import com.redcode.im.androidapp.feature.chat.v4.v4FontScalePercent
import com.redcode.im.androidapp.feature.chat.v4.v4SendProgressPercent
import com.redcode.im.androidapp.feature.chat.v4.V4BigEmojiGlyphs
import com.redcode.im.androidapp.feature.chat.v4.V4BubblelessMessage
import com.redcode.im.androidapp.feature.chat.v4.V4ComposerTab
import com.redcode.im.androidapp.feature.chat.v4.V4EmojiAsset
import com.redcode.im.androidapp.feature.chat.v4.V4EmojiCatalog
import com.redcode.im.androidapp.feature.chat.v4.V4EmojiGlyph
import com.redcode.im.androidapp.feature.chat.v4.V4EmojiStickerPanel
import com.redcode.im.androidapp.feature.chat.v4.V4LinkPreviewCard
import com.redcode.im.androidapp.feature.chat.v4.V4LinkPreviewComposerBar
import com.redcode.im.androidapp.feature.chat.v4.V4StickerImage
import com.redcode.im.androidapp.feature.chat.v4.V4VoiceRecordingOverlay
import com.redcode.im.androidapp.feature.chat.v4.V4VoiceZone
import com.redcode.im.androidapp.feature.chat.v4.v4BigEmojiOf
import com.redcode.im.androidapp.feature.chat.v4.v4DisplayedRecentEmoji
import com.redcode.im.androidapp.feature.chat.v4.v4FirstLink
import com.redcode.im.androidapp.feature.chat.v4.v4RecentStickers
import com.redcode.im.androidapp.feature.chat.v4.v4ShowLinkPreviewCard
import com.redcode.im.androidapp.feature.chat.v4.v4VoiceTooShort
import com.redcode.im.androidapp.core.lifecycle.rememberOwnedViewModel
import com.redcode.im.androidapp.core.model.linkPreview
import com.redcode.im.androidapp.core.model.stickerPart
import com.redcode.im.androidapp.ui.i18n.localizeChatPreview
import androidx.compose.runtime.mutableLongStateOf
import kotlinx.coroutines.flow.collectLatest
import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.SystemClock
import android.graphics.BitmapFactory
import android.provider.OpenableColumns
import android.provider.Settings
import android.widget.VideoView
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.BackHandler
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.SizeTransform
import androidx.compose.animation.animateContentSize
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.StartOffset
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.content.TransferableContent
import androidx.compose.foundation.content.MediaType
import androidx.compose.foundation.content.consume
import androidx.compose.foundation.content.hasMediaType
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.ui.semantics.Role
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.WindowInsetsSides
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.exclude
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.imeAnimationTarget
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.only
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.requiredHeight
import androidx.compose.foundation.layout.requiredSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.ArrowBack
import androidx.compose.material.icons.automirrored.filled.Reply
import androidx.compose.material.icons.automirrored.filled.Send
import androidx.compose.material.icons.automirrored.filled.StickyNote2
import androidx.compose.material.icons.filled.ChevronRight
import androidx.compose.material.icons.filled.Add
import androidx.compose.material.icons.filled.BookmarkBorder
import androidx.compose.material.icons.filled.ClosedCaption
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.Description
import androidx.compose.material.icons.filled.EmojiEmotions
import androidx.compose.material.icons.filled.FolderZip
import androidx.compose.material.icons.filled.Image
import androidx.compose.material.icons.filled.Keyboard
import androidx.compose.material.icons.filled.Mic
import androidx.compose.material.icons.filled.MoreHoriz
import androidx.compose.material.icons.filled.Pause
import androidx.compose.material.icons.filled.PhotoCamera
import androidx.compose.material.icons.filled.PlayArrow
import androidx.compose.material.icons.filled.QuestionMark
import androidx.compose.material.icons.filled.Slideshow
import androidx.compose.material.icons.filled.TableChart
import androidx.compose.material.icons.filled.Videocam
import androidx.compose.material3.Button
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.ModalBottomSheet
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberModalBottomSheetState
import androidx.compose.material3.SmallFloatingActionButton
import androidx.compose.material.icons.filled.KeyboardArrowDown
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.lifecycle.viewModelScope
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.geometry.RoundRect
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.PathFillType
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.input.nestedscroll.NestedScrollConnection
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.input.nestedscroll.nestedScroll
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.LocalResources
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.input.pointer.positionChanged
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.LayoutCoordinates
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.layout.boundsInWindow
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.semantics.stateDescription
import androidx.compose.ui.semantics.testTagsAsResourceId
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.stickers.localizedLabel
import com.redcode.im.androidapp.feature.stickers.localizedName
import com.redcode.im.androidapp.PermissionRecoveryBanner
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.crash.CrashLog
import com.redcode.im.androidapp.core.model.ChatBackgroundOption
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.Contact
import com.redcode.im.androidapp.core.model.GroupMemberProfilePrivacy
import com.redcode.im.androidapp.core.model.groupSenderDisplayName
import com.redcode.im.androidapp.core.model.FriendRemarks
import com.redcode.im.androidapp.core.model.friendAwareSenderName
import com.redcode.im.androidapp.feature.rooms.GroupMemberContactHost
import com.redcode.im.androidapp.feature.rooms.GroupMemberContactTarget
import com.redcode.im.androidapp.feature.rooms.GroupMemberDirectChatOpener
import com.redcode.im.androidapp.feature.rooms.GroupMemberTapAction
import com.redcode.im.androidapp.feature.rooms.resolveGroupMemberTap
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.StickerItem
import com.redcode.im.androidapp.core.model.StickerPack
import com.redcode.im.androidapp.core.model.chatBackgroundOptions
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.showsGroupAnnouncementViewAction
import com.redcode.im.androidapp.crash.RedCodeChatTrace
import com.redcode.im.androidapp.core.model.withoutAttachmentPlaceholders
import com.redcode.im.androidapp.data.media.ImageThumbnailExtractor
import com.redcode.im.androidapp.data.media.formatFileSize
import com.redcode.im.androidapp.data.media.guessMimeFromName
import com.redcode.im.androidapp.data.media.prepareImageForSend
import com.redcode.im.androidapp.data.media.resolveMime
import com.redcode.im.androidapp.data.media.VideoThumbnailExtractor
import com.redcode.im.androidapp.feature.permissions.PermissionRecoveryState
import com.redcode.im.androidapp.feature.permissions.RuntimePermissionKind
import com.redcode.im.androidapp.feature.chat.v4.V4BubbleKind
import com.redcode.im.androidapp.feature.chat.v4.V4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.V4AlbumLayout
import com.redcode.im.androidapp.feature.chat.v4.V4ChatTopBar
import com.redcode.im.androidapp.feature.chat.v4.V4ComposerRoundButton
import com.redcode.im.androidapp.feature.chat.v4.V4ForwardHeader
import com.redcode.im.androidapp.feature.chat.v4.V4MessageAvatarSize
import com.redcode.im.androidapp.feature.chat.v4.V4MessageGrouping
import com.redcode.im.androidapp.feature.chat.v4.V4QuoteCard
import com.redcode.im.androidapp.feature.chat.v4.rememberV4InlineEmojiContent
import com.redcode.im.androidapp.feature.chat.v4.v4InlineEmojiRuns
import com.redcode.im.androidapp.feature.chat.v4.v4WithInlineEmoji
import com.redcode.im.androidapp.feature.chat.v4.V4RetryButton
import com.redcode.im.androidapp.feature.chat.v4.V4TimelinePill
import com.redcode.im.androidapp.feature.chat.v4.V4UnreadSeparator
import com.redcode.im.androidapp.feature.chat.v4.v4AlbumLayout
import com.redcode.im.androidapp.feature.chat.v4.v4BackUnreadLabel
import com.redcode.im.androidapp.feature.chat.v4.v4BubbleBackground
import com.redcode.im.androidapp.feature.chat.v4.v4BubbleKind
import com.redcode.im.androidapp.feature.chat.v4.v4BubblePalette
import com.redcode.im.androidapp.feature.chat.v4.v4BubbleShape
import com.redcode.im.androidapp.feature.chat.v4.v4ChatWallpaper
import com.redcode.im.androidapp.feature.chat.v4.v4ComposerGlass
import com.redcode.im.androidapp.feature.chat.v4.v4ForwardSource
import com.redcode.im.androidapp.feature.chat.v4.v4GroupMemberCountVisible
import com.redcode.im.androidapp.feature.chat.v4.v4MessageGroupings
import com.redcode.im.androidapp.feature.chat.v4.v4SenderNameColorIndex
import com.redcode.im.androidapp.feature.chat.v4.v4FirstUnreadAnchor
import com.redcode.im.androidapp.feature.chat.v4.V4ChatSearchDock
import com.redcode.im.androidapp.feature.chat.v4.V4ChatSearchNoneCard
import com.redcode.im.androidapp.feature.chat.v4.V4ChatSearchState
import com.redcode.im.androidapp.feature.chat.v4.V4ChatSearchTopBar
import com.redcode.im.androidapp.feature.chat.v4.V4ForwardPage
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuContext
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuOverlay
import com.redcode.im.androidapp.feature.chat.v4.V4MessageSelection
import com.redcode.im.androidapp.feature.chat.v4.V4PinnedBar
import com.redcode.im.androidapp.feature.chat.v4.V4PinnedCarousel
import com.redcode.im.androidapp.feature.chat.v4.V4ReadStack
import com.redcode.im.androidapp.feature.chat.v4.V4ReadsPage
import com.redcode.im.androidapp.feature.chat.v4.V4SelectionBar
import com.redcode.im.androidapp.feature.chat.v4.V4PeerAccountDeletedBanner
import com.redcode.im.androidapp.feature.chat.v4.V4GroupComposerBlocked
import com.redcode.im.androidapp.feature.chat.v4.V4PeerAccountDeletedComposer
import com.redcode.im.androidapp.feature.chat.v4.withAccountDeletedTag
import com.redcode.im.androidapp.feature.chat.v4.V4SelectionCircle
import com.redcode.im.androidapp.feature.chat.v4.V4SelectionTopBar
import com.redcode.im.androidapp.feature.chat.v4.V4TranslationMenuState
import com.redcode.im.androidapp.feature.chat.v4.v4MessageMenuItems
import com.redcode.im.androidapp.feature.chat.v4.v4ReadersExcludingSender
import com.redcode.im.androidapp.feature.chat.v4.withV4SearchHighlights
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4Sheet
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.ui.platform.LocalConfiguration
import androidx.compose.foundation.combinedClickable
import androidx.compose.ui.layout.onSizeChanged
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.ui.graphics.RectangleShape
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.semantics.onLongClick
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeSystemMessage
import com.redcode.im.androidapp.ui.i18n.appPlural
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.i18n.LocalAppLanguage
import java.io.File
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneId
import java.util.Locale
import java.time.format.DateTimeFormatter
import kotlin.math.abs
import kotlin.math.PI
import kotlin.math.roundToInt
import kotlin.math.sin
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.conflate
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

private const val IME_ACTION_COOLDOWN_MS = 240L
private val MESSAGE_TIMELINE_BOTTOM_PADDING = 12.dp
/** 往更早方向滚动时，离已加载的最早一条还差这么多项就开始加载下一页。 */
internal const val HISTORY_PREFETCH_ITEMS = 40

/** 连续到达的远端变化，两次替换列表快照之间的最小间隔（第一条不等）。 */
internal const val REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS = 150L

/** 离开底部持续这么久才显示“回到底部”按钮（跟随新消息的一两帧不算离开）。 */
private const val SCROLL_DOWN_SHOW_DELAY_MS = 150L

/** 打开有未读的会话时，等首屏刷新给出落点的最长时间；超时先按本机未读数显示缓存。 */
private const val UNREAD_LANDING_MAX_WAIT_MS = 3_000L

/** 倒排时间线（第 0 项是最新一条）：视口里最靠下的一项在最新 3 项之内算“在底部附近”，新消息到达时跟随。 */
internal fun isNearReversedTimelineBottom(firstVisibleItemIndex: Int): Boolean = firstVisibleItemIndex <= 2

/** 距上次替换列表快照不足最小间隔时还要等多久（毫秒）；从未替换过或已超过间隔为 0。 */
internal fun remoteTimelineApplyDelayMs(
    nowMs: Long,
    lastApplyAtMs: Long,
    minIntervalMs: Long = REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS,
): Long {
    if (lastApplyAtMs <= 0L) return 0L
    return (minIntervalMs - (nowMs - lastApplyAtMs)).coerceIn(0L, minIntervalMs)
}

/** 倒排时间线：正往更早方向滚、视口最上面一项离列表末尾（最早一条）不超过 [prefetchItems] 项时加载更早历史。 */
internal fun shouldLoadOlderHistory(
    totalItemsCount: Int,
    lastVisibleItemIndex: Int,
    scrollingTowardOlder: Boolean,
    prefetchItems: Int = HISTORY_PREFETCH_ITEMS,
): Boolean =
    scrollingTowardOlder &&
        totalItemsCount > 0 &&
        lastVisibleItemIndex >= 0 &&
        totalItemsCount - 1 - lastVisibleItemIndex <= prefetchItems

/**
 * 本轮新出现的消息里哪些播入场动画：本人待发消息被服务端确认（`local-` 条目消失、换成正式 id）不是新消息，
 * 再播一次会让刚发出的气泡闪一下。
 */
internal fun messageEntryAnimationIds(
    newIds: Set<String>,
    removedIds: Set<String>,
    selfSentIds: Set<String>,
): Set<String> = if (removedIds.any { it.startsWith("local-") }) newIds - selfSentIds else newIds

/** 首屏刷新还没回来时能否先显示本机缓存：打开时没有未读才行（有未读要等落点，见 [UNREAD_LANDING_MAX_WAIT_MS]）。 */
internal fun shouldRevealCachedTimelineEarly(openedWithUnread: Boolean): Boolean = !openedWithUnread

/**
 * 打开会话时是否有未读。入口带来的摘要不一定可靠（通知、搜索、群资料“发消息”等入口是临时拼的摘要），
 * 再看本机会话库里同一会话的实时摘要，任一处有未读或未读 @ 就算有。
 */
internal fun hasUnreadAtOpen(opened: ChatSummary, live: ChatSummary?): Boolean =
    opened.unreadCount > 0 ||
        opened.unreadMentionCount > 0 ||
        (live != null && (live.unreadCount > 0 || live.unreadMentionCount > 0))

/**
 * 新到的消息是否按“实时到达”处理（播入场动画、在底部附近时跟到最新）。首屏落点完成前，或缓存先显示后刷新落点还没做时，
 * 这批消息是首屏刷新补回来的，位置交给落点逻辑；否则落点后会被拉回底部、错过第一条未读。
 */
internal fun shouldTreatAsLiveArrival(initialPositioned: Boolean, refreshLandingPending: Boolean): Boolean =
    initialPositioned && !refreshLandingPending

internal fun shouldFollowRemoteMessages(
    forceScrollToBottom: Boolean,
    nearBottom: Boolean,
): Boolean = forceScrollToBottom || nearBottom

// Rendering new data must not depend on whether the user has touched the list.
internal fun shouldRefreshRenderedTimeline(
    renderedTimelineIsEmpty: Boolean,
    hasLocalTimelineMutation: Boolean,
    hasRemoteTimelineMutation: Boolean,
): Boolean = renderedTimelineIsEmpty || hasLocalTimelineMutation || hasRemoteTimelineMutation

internal fun shouldBatchRemoteTimelineMutation(
    isInitialPositioning: Boolean,
    hasLocalTimelineMutation: Boolean,
    hasRemoteTimelineMutation: Boolean,
): Boolean =
    !isInitialPositioning &&
        !hasLocalTimelineMutation &&
        hasRemoteTimelineMutation

/** 首屏刷新失败后，连接提示从显示变为消失（连接恢复）时自动重试一次。 */
internal fun shouldRetryInitialMessagesOnConnectionChange(
    previous: com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner,
    current: com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner,
    initialMessagesFailed: Boolean,
): Boolean =
    initialMessagesFailed &&
        previous != com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Hidden &&
        current == com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Hidden

/**
 * 首屏阶段。本机有消息时不依赖网络结果：由时间线完成落点后转入 [InitialTimelinePhase.Revealed]；
 * 只有本机一条都没有时才显示加载中 / 加载失败。已显示的时间线不会因为后台重试而收起。
 */
internal fun nextInitialTimelinePhase(
    current: InitialTimelinePhase,
    isLoading: Boolean,
    hasError: Boolean,
    messagesEmpty: Boolean,
): InitialTimelinePhase =
    when {
        !messagesEmpty && current == InitialTimelinePhase.Revealed -> InitialTimelinePhase.Revealed
        !messagesEmpty -> InitialTimelinePhase.Positioning
        isLoading -> InitialTimelinePhase.Loading
        hasError -> InitialTimelinePhase.Failure
        else -> InitialTimelinePhase.Revealed
    }

private enum class CameraCaptureKind {
    Photo,
    Video,
}

private enum class ComposerPanel {
    Emoji,
}

enum class ChatDetailAction {
    Search,
    Settings,
    ClearHistory,

    /** 011 T049：群资料“更多 → 查看置顶消息”。 */
    PinnedMessages,
}

private data class PendingPastedImage(
    val bytes: ByteArray,
    val mime: String,
    val preview: ImageBitmap,
)

private enum class VoiceDragTarget {
    Cancel,
    Transcribe,
}

internal enum class InitialTimelinePhase {
    Loading,
    Positioning,
    Revealed,
    Failure,
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
fun ChatDetailScreen(
    summary: ChatSummary,
    viewModel: ChatDetailViewModel,
    onBack: () -> Unit,
    isEntryTransitionSettled: Boolean = true,
    initialHighlightMessageId: String? = null,
    onHighlightConsumed: () -> Unit = {},
    onOpenAnnouncement: (() -> Unit)? = null,
    onOpenConversationDetail: () -> Unit = {},
    pendingAction: ChatDetailAction? = null,
    onActionConsumed: () -> Unit = {},
    audioRecorder: AudioRecorder? = null,
    accessToken: String = "",
    avatarCacheRepository: AvatarCacheRepository? = null,
    /** 私聊对方的在线状态（来自 PresenceRepository）；null 表示未知，不显示副标题。 */
    peerPresence: com.redcode.im.androidapp.data.presence.UserPresence? = null,
    /** 好友列表（群成员资料卡显示名优先取我方备注）。 */
    friendContacts: List<Contact> = emptyList(),
    /** 群内点头像/名称联系成员后打开私聊；为空时头像不可点击。 */
    onOpenGroupMemberDirectChat: GroupMemberDirectChatOpener? = null,
    /** 其它会话里有未读的个数：显示在返回按钮上（原型 `gBack` 的计数）。 */
    otherUnreadChatCount: Int = 0,
    /** 当前在线的用户 id；目前只用于私聊顶栏头像的在线点。 */
    onlineUserIds: Set<String> = emptySet(),
    /** 群成员数（房间信息里的总数）；为空时用已加载的成员列表大小。 */
    groupMemberCount: Int? = null,
    /** 贴纸面板“添加贴纸”：打开我的贴纸 / 贴纸商店；为空时不显示入口。 */
    onOpenStickers: (() -> Unit)? = null,
    /** 019 T045：会话列表里这个私聊最新的 `peer_deleted`（[summary] 是打开时的快照）。 */
    livePeerDeleted: Boolean = false,
    /** 011 T046：连接状态提示（等待网络 / 连接中），替换顶栏副标题。 */
    connectionBanner: com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner =
        com.redcode.im.androidapp.feature.chat.v4.V4ConnectionBanner.Hidden,
    /** 011 T049：“对方已删除你”锁定时输入栏位置的“删除聊天”（只删自己这边）。 */
    onDeleteChat: () -> Unit = {},
) {
    val uiState by viewModel.uiState.collectAsStateWithLifecycle()
    val v4Colors = V4Theme.colors
    // 019 FR-015：私聊对方已注销（`/chats` 的 `peer_deleted`，或好友列表里的已注销标记）。
    // T045：会话打开期间对方注销——会话列表刷新后的 `peer_deleted`（[livePeerDeleted]）或发送被拒 40306 都立即切到禁用态。
    val peerDeletedBySend by viewModel.peerAccountDeletedBySend.collectAsStateWithLifecycle()
    val peerAccountDeleted =
        summary.roomType == ChatRoomType.Direct &&
            (summary.peerDeleted || livePeerDeleted || peerDeletedBySend || friendContacts.any { it.userId == summary.friendUserId && it.accountDeleted })
    // 019 FR-011：开通 `chat.peer_history_view` 时读取对方操作记录，在时间线插入“对方已清空 / 删除聊天记录 / 删除你”。
    val entitlementsNow by com.redcode.im.androidapp.data.entitlements.AccountEntitlements.flow.collectAsStateWithLifecycle()
    LaunchedEffect(summary.roomId, entitlementsNow.peerHistoryView) {
        if (summary.roomType == ChatRoomType.Direct && entitlementsNow.peerHistoryView) viewModel.refreshPeerEvents()
    }
    // 011 T052（W5）：会话打开期间对方删除好友（WS `friendship_deleted`）时重读对方操作记录，提示与输入锁定实时出现。
    LaunchedEffect(summary.roomId, summary.friendUserId, entitlementsNow.peerHistoryView) {
        if (summary.roomType != ChatRoomType.Direct || !entitlementsNow.peerHistoryView) return@LaunchedEffect
        com.redcode.im.androidapp.realtime.PeerRealtimeSignals.friendshipDeleted.collect { peerUserId ->
            if (summary.friendUserId == null || summary.friendUserId == peerUserId) viewModel.refreshPeerEvents()
        }
    }
    // 011 T049：对方已删除你——顶部提示条、输入禁用，输入栏位置换成“删除聊天”（原型中文特供版）。
    val removedByPeer by viewModel.peerRemovedYou.collectAsStateWithLifecycle()
    val peerRemovedYou =
        com.redcode.im.androidapp.feature.chat.v4.v4PeerRemovedYouLock(
            roomType = summary.roomType,
            peerHistoryView = entitlementsNow.peerHistoryView,
            removedByPeer = removedByPeer,
            peerAccountDeleted = peerAccountDeleted,
        )
    var confirmDeletePeerRemovedChat by remember(viewModel) { mutableStateOf(false) }
    var memberContactTarget by remember(viewModel) { mutableStateOf<GroupMemberContactTarget?>(null) }
    val currentFriendContacts by rememberUpdatedState(friendContacts)
    val profileAdminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
    // 好友备注（V23-30）：发送者名、引用、置顶、会话内搜索按 备注 > 昵称 > 账号 显示，备注变化后自动刷新。
    val friendRemarks by FriendRemarks.flow.collectAsState()
    // 群聊点击发送者头像/名称：先按「群成员资料仅群主/管理员可见」判定受限（轻提示），
    // 再按 viewer 角色 × 对方角色 × 群开关判定，不可联系时返回 null（无反应）。
    val senderContactFor: ((String) -> GroupMemberTapAction?)? =
        if (summary.roomType == ChatRoomType.Group && onOpenGroupMemberDirectChat != null) {
            { senderId ->
                resolveGroupMemberTap(
                    targetUserId = senderId,
                    currentUserId = viewModel.currentUserIdForUi,
                    viewerRole = uiState.myGroupRole,
                    memberCanContactAdmins = uiState.memberCanContactAdmins,
                    members = uiState.groupMembers,
                    ownerId = uiState.groupOwnerId,
                    friends = currentFriendContacts,
                    adminOnly = profileAdminOnly,
                )
            }
        } else {
            null
        }
    if (onOpenGroupMemberDirectChat != null) {
        GroupMemberContactHost(
            target = memberContactTarget,
            accessToken = accessToken,
            avatarCacheRepository = avatarCacheRepository,
            onOpenDirectChat = onOpenGroupMemberDirectChat,
            onDismiss = { memberContactTarget = null },
        )
    }
    val lifecycleOwner = LocalLifecycleOwner.current
    val context = LocalContext.current
    val resources = LocalResources.current
    val focusManager = LocalFocusManager.current
    val activity = remember(context) { context.findActivity() }
    val scope = rememberCoroutineScope()
    val pasteScope = remember(viewModel) { CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate) }
    DisposableEffect(pasteScope) { onDispose { pasteScope.cancel() } }
    var pastedImage by remember(viewModel) { mutableStateOf<PendingPastedImage?>(null) }
    // 图片默认压缩；打开后以原图（不压缩）走图片通道发送。仅本次会话内记住，不持久化。
    var sendOriginalImages by remember(viewModel) { mutableStateOf(false) }
    // 011 T050：聊天设置“发送图片时压缩”关闭时，默认勾选原图。
    com.redcode.im.androidapp.feature.settings.v4.V4ApplyDefaultSendOriginal { sendOriginalImages = it }
    var readingPastedImage by remember(viewModel) { mutableStateOf(false) }
    // 选取大文件后复制到应用缓存期间（气泡出现之前）的“准备中”提示。
    var preparingPickedAttachment by remember(viewModel) { mutableStateOf(false) }
    var preparingPastedImage by remember(viewModel) { mutableStateOf(false) }
    val initialOverlayInteractionSource = remember { MutableInteractionSource() }
    var initialTimelinePhase by remember(viewModel) { mutableStateOf(InitialTimelinePhase.Loading) }
    var microphonePermissionState by remember { mutableStateOf(PermissionRecoveryState()) }
    var showClearHistoryDialog by remember { mutableStateOf(false) }
    var showPinnedMessagesSheet by remember(viewModel) { mutableStateOf(false) }
    var showPollDialog by remember(viewModel) { mutableStateOf(false) }
    val pollCreationAllowed by viewModel.pollCreationAllowed.collectAsStateWithLifecycle()
    var showMorePanel by remember { mutableStateOf(false) }
    var voiceDragTarget by remember { mutableStateOf<VoiceDragTarget?>(null) }
    var voiceStartedAtMillis by remember { mutableStateOf<Long?>(null) }
    var voiceStartJob by remember { mutableStateOf<Job?>(null) }
    val voiceMachine = remember { VoiceRecordingStateMachine() }
    // v4 录音（011 T027 2b）：覆盖层三个目标（取消 / 锁定 / 转文字）的位置、当前命中目标、是否已锁定、按下时间。
    var voiceZone by remember { mutableStateOf<V4VoiceZone?>(null) }
    val voiceZoneBounds = remember { androidx.compose.runtime.mutableStateMapOf<V4VoiceZone, Rect>() }
    var voiceLocked by remember { mutableStateOf(false) }
    var voicePressedAt by remember { mutableLongStateOf(0L) }
    val voiceTooShortText = appString(R.string.v4_voice_too_short)
    var showSearch by remember { mutableStateOf(false) }
    var showChatSettings by remember { mutableStateOf(false) }
    var actionSheetMessageId by remember { mutableStateOf<String?>(null) }
    // 复制正文/片段后的轻提示，以及正文可点击片段（链接/邮箱/电话/卡号）的操作入口。
    var chatInfoToast by remember { mutableStateOf<String?>(null) }
    val memberRestrictedText = appString(R.string.group_member_profile_restricted)
    val textEntityHost = rememberChatTextEntityHost(onToast = { chatInfoToast = it })
    var translatePickerMessageId by remember { mutableStateOf<String?>(null) }
    var mediaPreview by remember { mutableStateOf<MediaPreviewRequest?>(null) }
    // v4 交互状态（011 T027 第二部分 2a）：长按菜单、多选、转发页、已读详情、置顶条轮换、会话内搜索。
    var menuReadStack by remember { mutableStateOf<V4ReadStack?>(null) }
    var selection by remember(viewModel) { mutableStateOf<V4MessageSelection?>(null) }
    // 019 FR-005：删除（仅自己，私聊可勾选同时为对方删除）与撤回（双方）分开确认；null 表示未打开。
    var pendingMessageDelete by remember { mutableStateOf<List<String>?>(null) }
    var deleteForPeer by remember { mutableStateOf(false) }
    var pendingRecall by remember { mutableStateOf<List<String>?>(null) }
    var forwardMessages by remember(viewModel) { mutableStateOf<List<ChatMessage>?>(null) }
    var readsMessage by remember(viewModel) { mutableStateOf<ChatMessage?>(null) }
    var pinCarousel by remember(viewModel) { mutableStateOf(V4PinnedCarousel()) }
    var confirmUnpinAll by remember { mutableStateOf(false) }
    var confirmInterruptedRetryId by remember { mutableStateOf<String?>(null) }
    var chatSearch by remember(viewModel) { mutableStateOf(V4ChatSearchState()) }
    var headerHeightPx by remember { mutableIntStateOf(0) }
    val openReads: (ChatMessage) -> Unit = { readsMessage = it }
    BackHandler(enabled = selection != null) { selection = null }
    BackHandler(enabled = showSearch && selection == null) {
        showSearch = false
        chatSearch = V4ChatSearchState()
    }
    LaunchedEffect(uiState.messages) {
        selection = selection?.prune(uiState.messages)
    }
    LaunchedEffect(showSearch, chatSearch.trimmedQuery) {
        val query = chatSearch.trimmedQuery
        if (!showSearch || query.isEmpty()) {
            if (chatSearch.searchedQuery != null || chatSearch.resultIds.isNotEmpty()) {
                chatSearch = chatSearch.copy(resultIds = emptyList(), index = 0, searchedQuery = null, isSearching = false)
            }
            return@LaunchedEffect
        }
        delay(350)
        val results =
            try {
                viewModel.searchInRoom(query)
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                viewModel.showError(error.message ?: resources.getString(R.string.g1_search_messages_failed))
                emptyList()
            }
        chatSearch = chatSearch.applyResults(results, query)
        chatSearch.currentId?.let(viewModel::jumpToMessage)
    }
    LaunchedEffect(summary.roomId) {
        // U5：记录当前页面上下文，崩溃记录随带上送（R3）
        CrashLog.instance.setActivePage("chat:${summary.roomId}")
    }
    BackHandler(enabled = mediaPreview != null) {
        mediaPreview = null
    }
    LaunchedEffect(pendingAction) {
        when (pendingAction) {
            ChatDetailAction.Search -> showSearch = true
            ChatDetailAction.Settings -> showChatSettings = true
            // 入口已按权限显示（私聊信息页 / 群资料“更多”仅群主）；本地再兜底一次（审查 #15），
            // 没有权限时不弹确认框；确认后 clearHistory 仍会再校验服务端存储模式。
            ChatDetailAction.ClearHistory -> {
                // 权限在会话打开时异步解析：最多等 1.5 秒。
                val allowed = withTimeoutOrNull(1_500L) { viewModel.uiState.first { it.canClearHistory } } != null
                if (allowed) {
                    showClearHistoryDialog = true
                } else {
                    chatInfoToast = AppText.string(R.string.g1_clear_history_not_allowed)
                }
            }
            ChatDetailAction.PinnedMessages -> {
                // 从群目录直接进来时会话刚打开，置顶列表可能还在加载：最多等 1.5 秒。
                val pinned =
                    withTimeoutOrNull(1_500L) { viewModel.uiState.first { it.pinnedMessages.isNotEmpty() } }?.pinnedMessages
                        ?: viewModel.uiState.value.pinnedMessages
                if (pinned.isEmpty()) {
                    chatInfoToast = AppText.string(R.string.v4_011m_no_pinned_messages)
                } else {
                    showPinnedMessagesSheet = true
                }
            }
            null -> Unit
        }
        onActionConsumed()
    }
    // 011 T027 2b：链接预览草稿（输入停 500ms 后检测首个链接）、表情 / 贴纸最近使用。
    val linkPreviewDraft by viewModel.linkPreviewDraft.collectAsStateWithLifecycle()
    val sendTranslation by viewModel.sendTranslationState.collectAsStateWithLifecycle()
    val recentEmojiKeys by viewModel.recentEmoji.collectAsStateWithLifecycle()
    val recentStickerKeys by viewModel.recentStickers.collectAsStateWithLifecycle()
    // 本机“显示链接预览”关闭，或服务端“发送链接预览”（`link_preview_enabled`）关闭时，输入框都不再解析预览。
    val linkPreviewDisplay = V4Theme.appearance.linkPreviewDisplay && com.redcode.im.androidapp.feature.settings.v4.LocalV4LinkPreviewSendEnabled.current
    LaunchedEffect(viewModel, linkPreviewDisplay) {
        snapshotFlow { viewModel.composerState.text.toString() }
            .collectLatest { text ->
                if (v4FirstLink(text) != null) delay(500)
                viewModel.updateLinkPreviewDraft(text, linkPreviewDisplay)
            }
    }
    val listState = rememberLazyListState()
    // 015 FR-023：跳到底部按钮“跳到第一条未读”的滚动请求（时间线按条目 key 找位置，不高亮）。
    var jumpToMessageRequest by remember(viewModel) { mutableStateOf<TimelineJumpRequest?>(null) }
    val headerScrolled by remember(listState) {
        derivedStateOf {
            listState.firstVisibleItemIndex > 0 || listState.firstVisibleItemScrollOffset > 0
        }
    }
    val resolvedAudioRecorder =
        audioRecorder
            ?: remember(context.applicationContext) {
                AndroidMediaRecorderAudioRecorder(context.applicationContext)
            }
    var isRecordingVoice by remember { mutableStateOf(false) }
    var voiceOverlayActive by remember { mutableStateOf(false) }

    fun startVoiceRecording() {
        if (
            isRecordingVoice ||
            viewModel.isAttachmentUploading ||
            uiState.voiceTranscription.phase != VoiceTranscriptionPhase.Idle
        ) {
            return
        }
        val output =
            File(context.cacheDir, "redcode-voice/voice-${System.currentTimeMillis()}.m4a")
        if (voiceMachine.press() != VoiceRecordingCommand.StartRecorder) return
        // 注意：不再取消 start 协程。start 内部切到主线程创建并启动 MediaRecorder，
        // 取消只会让已启动的录音器残留；松手早于启动完成由状态机在 onStarted 时安全取消。
        voiceStartJob =
            scope.launch {
            runCatchingCancellable { resolvedAudioRecorder.start(output.absolutePath) }
                .onSuccess {
                    voiceStartJob = null
                    when (voiceMachine.onStarted()) {
                        VoiceRecordingCommand.CancelRecorder -> {
                            resolvedAudioRecorder.cancel()
                            isRecordingVoice = false
                            voiceOverlayActive = false
                            voiceStartedAtMillis = null
                        }
                        else -> {
                            isRecordingVoice = true
                            voiceOverlayActive = true
                            voiceStartedAtMillis = SystemClock.uptimeMillis()
                        }
                    }
                }
                .onFailure { error ->
                    voiceStartJob = null
                    voiceMachine.onStartFailed()
                    if (error !is kotlinx.coroutines.CancellationException) {
                        viewModel.showError(error.message ?: resources.getString(R.string.voice_record_start_failed))
                    }
                }
            }
    }

    fun stopVoiceRecordingAndSend() {
        if (!isRecordingVoice) return
        isRecordingVoice = false
        voiceOverlayActive = false
        voiceStartedAtMillis = null
        scope.launch {
            runCatchingCancellable { resolvedAudioRecorder.stop() }
                .onSuccess { result ->
                    val bytes =
                        runCatchingCancellable { File(result.path).readBytes() }
                            .getOrDefault(ByteArray(0))
                    if (bytes.isEmpty()) {
                        viewModel.showError(resources.getString(R.string.voice_record_file_empty))
                        return@onSuccess
                    }
                    viewModel.uploadAndSendAttachment(
                        file =
                            AttachmentUploadPayload(
                                bytes = bytes,
                                fileName = "voice-${System.currentTimeMillis()}.m4a",
                                mime = "audio/mp4",
                                durationMs = result.durationMs.toInt(),
                                localPath = result.path,
                            ),
                        type = MessagePartType.Audio,
                    )
                }
                .onFailure { error ->
                    viewModel.showError(error.message ?: resources.getString(R.string.voice_record_failed))
                }
        }
    }

    fun stopVoiceRecordingAndTranscribe() {
        if (!isRecordingVoice) return
        isRecordingVoice = false
        voiceStartedAtMillis = null
        scope.launch {
            runCatchingCancellable { resolvedAudioRecorder.stop() }
                .onSuccess { result ->
                    val file = File(result.path)
                    if (!file.isFile || file.length() == 0L) {
                        viewModel.showError(resources.getString(R.string.voice_record_file_empty))
                        return@onSuccess
                    }
                    viewModel.transcribeVoice(file.absolutePath)
                }
                .onFailure { error ->
                    viewModel.showError(error.message ?: resources.getString(R.string.voice_record_failed))
                }
        }
    }

    fun cancelVoiceRecording() {
        voiceDragTarget = null
        // Starting 阶段只登记“待取消”，等录音器真正启动后由 startVoiceRecording 的回调取消；
        // Recording 阶段立即取消。
        if (voiceMachine.cancel() != VoiceRecordingCommand.CancelRecorder) return
        voiceStartedAtMillis = null
        isRecordingVoice = false
        voiceOverlayActive = false
        resolvedAudioRecorder.cancel()
    }

    fun handleVoiceDrag(windowPosition: Offset) {
        if (voiceLocked) return
        val zone = voiceZoneBounds.entries.firstOrNull { (_, bounds) -> bounds.inflate(12f).contains(windowPosition) }?.key
        if (zone == V4VoiceZone.Lock) {
            // 拖到“锁定”：录音继续，松手不再结束（锁定前录音器还没启动完时不锁）。
            if (voiceMachine.lock()) {
                voiceLocked = true
                voiceZone = null
                voiceDragTarget = null
            }
            return
        }
        voiceZone = zone
        voiceDragTarget =
            when (zone) {
                V4VoiceZone.Cancel -> VoiceDragTarget.Cancel
                V4VoiceZone.Transcribe -> VoiceDragTarget.Transcribe
                else -> null
            }
    }

    fun finishVoiceRecording() {
        val target = voiceDragTarget
        voiceDragTarget = null
        voiceZone = null
        if (!voiceLocked && target == null && v4VoiceTooShort(SystemClock.uptimeMillis() - voicePressedAt)) {
            // 原型：不足 0.4 秒松手提示“按住说话，松开发送”，不发送。
            cancelVoiceRecording()
            chatInfoToast = voiceTooShortText
            return
        }
        val action =
            when (target) {
                VoiceDragTarget.Cancel -> VoiceReleaseAction.Cancel
                VoiceDragTarget.Transcribe -> VoiceReleaseAction.Transcribe
                null -> VoiceReleaseAction.Send
            }
        when (voiceMachine.release(action)) {
            VoiceRecordingCommand.FinishAndSend -> stopVoiceRecordingAndSend()
            VoiceRecordingCommand.FinishAndTranscribe -> stopVoiceRecordingAndTranscribe()
            VoiceRecordingCommand.CancelRecorder -> {
                voiceStartedAtMillis = null
                isRecordingVoice = false
                voiceOverlayActive = false
                resolvedAudioRecorder.cancel()
            }
            else -> Unit
        }
    }

    // 覆盖层按钮被（第二指）点击：与拖到按钮上松手等价。
    fun clickVoiceOverlayAction(action: VoiceReleaseAction) {
        voiceDragTarget = null
        when (voiceMachine.release(action)) {
            VoiceRecordingCommand.FinishAndSend -> stopVoiceRecordingAndSend()
            VoiceRecordingCommand.FinishAndTranscribe -> stopVoiceRecordingAndTranscribe()
            VoiceRecordingCommand.CancelRecorder -> {
                voiceStartedAtMillis = null
                isRecordingVoice = false
                voiceOverlayActive = false
                resolvedAudioRecorder.cancel()
            }
            else -> Unit
        }
    }

    BackHandler(enabled = isRecordingVoice || voiceMachine.isActive) { cancelVoiceRecording() }
    LaunchedEffect(isRecordingVoice) {
        if (!isRecordingVoice) {
            voiceLocked = false
            voiceZone = null
        }
    }
    DisposableEffect(lifecycleOwner) {
        val observer =
            androidx.lifecycle.LifecycleEventObserver { _, event ->
                if (event == androidx.lifecycle.Lifecycle.Event.ON_STOP) {
                    cancelVoiceRecording()
                    viewModel.onConversationLeft()
                }
            }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose {
            lifecycleOwner.lifecycle.removeObserver(observer)
            cancelVoiceRecording()
            viewModel.onConversationLeft()
        }
    }
    LaunchedEffect(isRecordingVoice, voiceStartedAtMillis) {
        val startedAt = voiceStartedAtMillis ?: return@LaunchedEffect
        while (isRecordingVoice) {
            delay(250)
            val elapsed = SystemClock.uptimeMillis() - startedAt
            if (voiceMachine.onTick(elapsed) == VoiceRecordingCommand.FinishAndSend) {
                // 达到 60 秒上限：自动结束并发送
                stopVoiceRecordingAndSend()
                break
            }
        }
    }

    var pendingCameraUri by remember { mutableStateOf<Uri?>(null) }
    var pendingCameraFile by remember { mutableStateOf<File?>(null) }
    var pendingCameraKind by remember { mutableStateOf<CameraCaptureKind?>(null) }

    fun consumeCameraResult(
        kind: CameraCaptureKind,
        success: Boolean,
        mime: String,
        extension: String,
    ) {
        val uri = pendingCameraUri
        val cameraFile = pendingCameraFile
        pendingCameraUri = null
        pendingCameraFile = null
        if (!success || uri == null) {
            viewModel.onAttachmentPickerCancelled()
            return
        }
        scope.launch {
            runCatchingCancellable {
                if (kind == CameraCaptureKind.Video) {
                    // 视频可能很大：流式复制到缓存，载荷只带文件引用，上传时分片流式读取。
                    val videoFileName = "camera-${System.currentTimeMillis()}$extension"
                    val videoFile =
                        withContext(Dispatchers.IO) {
                            context.contentResolver.openInputStream(uri)?.use { input ->
                                cachePickedAttachmentStreaming(context.cacheDir, videoFileName, input)
                            }
                        } ?: error(resources.getString(R.string.camera_file_read_failed))
                    val videoThumbnail =
                        withContext(Dispatchers.IO) {
                            val thumbnailsDirectory = File(context.cacheDir, "redcode-video-thumbs")
                            cameraFile
                                ?.takeIf { it.isFile }
                                ?.let { VideoThumbnailExtractor.extract(context, it.absolutePath, thumbnailsDirectory) }
                                ?: VideoThumbnailExtractor.extract(context, uri, thumbnailsDirectory)
                        }
                    return@runCatchingCancellable AttachmentUploadPayload(
                        fileName = videoFileName,
                        mime = mime,
                        size = videoFile.length(),
                        localPath = videoFile.absolutePath,
                        sourceFile = videoFile,
                        videoThumbnail = videoThumbnail,
                    )
                }
                val rawBytes =
                    withContext(Dispatchers.IO) { context.contentResolver.openInputStream(uri)?.use { it.readBytes() } }
                        ?: error(resources.getString(R.string.camera_file_read_failed))
                val rawFileName = "camera-${System.currentTimeMillis()}$extension"
                val prepared =
                    if (kind == CameraCaptureKind.Photo) {
                        prepareImageForSend(rawBytes, rawFileName, mime, original = sendOriginalImages)
                    } else {
                        null
                    }
                val bytes = prepared?.bytes ?: rawBytes
                val fileName = prepared?.fileName ?: rawFileName
                val outputMime = prepared?.mime ?: mime
                val localFile = File(context.cacheDir, "redcode-attachments/$fileName")
                withContext(Dispatchers.IO) {
                    localFile.parentFile?.mkdirs()
                    localFile.writeBytes(bytes)
                }
                val thumbnail =
                    if (kind == CameraCaptureKind.Video) {
                        val thumbnailsDirectory = File(context.cacheDir, "redcode-video-thumbs")
                        cameraFile
                            ?.takeIf { it.isFile }
                            ?.let { VideoThumbnailExtractor.extract(context, it.absolutePath, thumbnailsDirectory) }
                            ?: VideoThumbnailExtractor.extract(context, uri, thumbnailsDirectory)
                    } else {
                        ImageThumbnailExtractor.extract(bytes, File(context.cacheDir, "redcode-image-thumbs"))
                    }
                // 封面生成失败不再阻断发送：无封面继续发送（接收端用占位）。
                AttachmentUploadPayload(
                    bytes = bytes,
                    fileName = fileName,
                    mime = outputMime,
                    width = prepared?.width,
                    height = prepared?.height,
                    localPath = localFile.absolutePath,
                    videoThumbnail = thumbnail,
                )
            }.onSuccess { file ->
                viewModel.uploadAndSendAttachment(
                    file = file,
                    type = if (kind == CameraCaptureKind.Photo) MessagePartType.Image else MessagePartType.Video,
                )
            }.onFailure { error ->
                viewModel.showError(error.message ?: resources.getString(R.string.camera_file_read_failed))
            }
        }
    }

    val photoLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.TakePicture()) { success ->
            consumeCameraResult(
                kind = CameraCaptureKind.Photo,
                success = success,
                mime = "image/jpeg",
                extension = ".jpg",
            )
        }
    val videoLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.CaptureVideo()) { success ->
            consumeCameraResult(
                kind = CameraCaptureKind.Video,
                success = success,
                mime = "video/mp4",
                extension = ".mp4",
            )
        }
    val launchCameraCapture: (CameraCaptureKind) -> Unit = { kind ->
        val extension = if (kind == CameraCaptureKind.Photo) ".jpg" else ".mp4"
        val directory = "redcode-camera"
        val file =
            File(
                context.cacheDir,
                "$directory/${kind.name.lowercase()}-${System.currentTimeMillis()}$extension",
            )
        file.parentFile?.mkdirs()
        val uri =
            FileProvider.getUriForFile(
                context,
                "${context.packageName}.fileprovider",
                file,
            )
        pendingCameraUri = uri
        pendingCameraFile = file
        if (kind == CameraCaptureKind.Photo) {
            runCatching { photoLauncher.launch(uri) }.onFailure {
                com.redcode.im.androidapp.core.logging.AppLog.w("camera", "photo capture launch failed", it)
                pendingCameraUri = null
                pendingCameraFile = null
                viewModel.showError(resources.getString(R.string.attachment_read_failed))
            }
        } else {
            runCatching { videoLauncher.launch(uri) }.onFailure {
                com.redcode.im.androidapp.core.logging.AppLog.w("camera", "video capture launch failed", it)
                pendingCameraUri = null
                pendingCameraFile = null
                viewModel.showError(resources.getString(R.string.attachment_read_failed))
            }
        }
    }
    val cameraPermissionLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            val kind = pendingCameraKind
            pendingCameraKind = null
            if (granted && kind != null) {
                launchCameraCapture(kind)
            } else if (!granted) {
                viewModel.showError(resources.getString(R.string.camera_permission_required))
            }
        }
    fun openCameraCapture(kind: CameraCaptureKind) {
        if (ContextCompat.checkSelfPermission(context, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            launchCameraCapture(kind)
        } else {
            pendingCameraKind = kind
            cameraPermissionLauncher.launch(Manifest.permission.CAMERA)
        }
    }

    val microphonePermissionLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            microphonePermissionState =
                if (granted) {
                    microphonePermissionState.onGranted()
                } else {
                    microphonePermissionState.onDenied(
                        kind = RuntimePermissionKind.Microphone,
                        shouldShowRationale =
                            activity?.let {
                                ActivityCompat.shouldShowRequestPermissionRationale(it, Manifest.permission.RECORD_AUDIO)
                            } ?: false,
                    )
                }
        }
    // 011 T052：本次选择是否“以文件形式发送图片”（文件页第二行）；选择器返回后复位。
    var pickImageAsFile by remember { mutableStateOf(false) }
    val attachmentLauncher =
        rememberLauncherForActivityResult(ActivityResultContracts.OpenDocument()) { uri ->
            val asFile = pickImageAsFile
            pickImageAsFile = false
            if (uri == null) {
                viewModel.onAttachmentPickerCancelled()
                return@rememberLauncherForActivityResult
            }
            preparingPickedAttachment = true
            scope.launch {
                runCatchingCancellable {
                    val policy = runCatchingCancellable { viewModel.policyForPastedImage() }.getOrNull()
                    readPickedAttachment(
                        context,
                        uri,
                        compressImages = !sendOriginalImages && !asFile,
                        policy = policy,
                        encryptedUpload = viewModel.uploadsEncrypted(),
                        asFile = asFile,
                    )
                }.onSuccess { file ->
                    preparingPickedAttachment = false
                    viewModel.uploadAndSendAttachment(
                        file = file,
                        type = pickedAttachmentSendType(file.mime, file.fileName, asFile),
                    )
                }.onFailure { error ->
                    preparingPickedAttachment = false
                    viewModel.showError(error.message ?: resources.getString(R.string.attachment_read_failed))
                }
            }
        }

    // 011 T050：系统“分享到 Chatly”确认后打开本会话，附件与文字按会话内同一通道发送（附件读取、压缩、上传进度一致）。
    val pendingShare by com.redcode.im.androidapp.feature.share.PendingShareStore.pending.collectAsStateWithLifecycle()
    LaunchedEffect(pendingShare, summary.roomId) {
        val share = com.redcode.im.androidapp.feature.share.PendingShareStore.take(summary.roomId) ?: return@LaunchedEffect
        // 避免把 Activity context / resources 捕获进长生命周期的 viewModelScope（可能等待 5-10 分钟）。
        val appContext = context.applicationContext
        val appResources = appContext.resources
        // take() 会改动 pendingShare 让本效应重启，且打开会话时页面可能重建：发送放到会话 ViewModel 的作用域里。
        viewModel.viewModelScope.launch {
        // 审查 #10：被移出 / 全员禁言 / 被禁言的群不能发言，不先上传附件再被服务端拒绝。
        viewModel.uiState.value.groupComposerBlock?.let { block ->
            val reason =
                when (block) {
                    GroupComposerBlock.RemovedFromGroup -> R.string.v4_chat_group_removed_composer
                    GroupComposerBlock.GlobalMute -> R.string.v4_chat_group_global_mute_composer
                    GroupComposerBlock.SelfMuted -> R.string.server_msg_you_are_muted
                }
            com.redcode.im.androidapp.core.logging.AppLog.w("share", "dropped: composer blocked=$block")
            viewModel.showError(appResources.getString(reason))
            return@launch
        }
        val compress = com.redcode.im.androidapp.feature.settings.v4.v4CompressImagesSetting(appContext)
        share.uris.forEach { uri ->
            try {
                // 读取前再校验一次来源（本应用以自己的身份读取 Uri）：拒绝 file:// 与本应用自己的 provider，且须仍有读授权。
                com.redcode.im.androidapp.feature.share.ShareUriPolicy.check(appContext, uri, hasReadGrant = false)?.let { rejection ->
                    com.redcode.im.androidapp.core.logging.AppLog.w("share", "stream rejected before read reason=$rejection")
                    error(appResources.getString(R.string.attachment_read_failed))
                }
                val policy = try { viewModel.policyForPastedImage() } catch (c: kotlinx.coroutines.CancellationException) { throw c } catch (_: Throwable) { null }
                val file = readPickedAttachment(appContext, uri, compressImages = compress, policy = policy, encryptedUpload = viewModel.uploadsEncrypted())
                // 会话一次只允许一个附件在上传：逐个等前一个结束再发；不带输入框里的草稿。
                kotlinx.coroutines.withTimeoutOrNull(5 * 60_000L) {
                    while (viewModel.isAttachmentUploading) kotlinx.coroutines.delay(200)
                }
                viewModel.uploadAndSendAttachment(file = file, type = inferPickedAttachmentType(file.mime, file.fileName), text = null)
                com.redcode.im.androidapp.core.logging.AppLog.i("share", "attachment queued type=${file.mime}")
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Throwable) {
                viewModel.showError(error.message ?: appResources.getString(R.string.attachment_read_failed))
            }
        }
        kotlinx.coroutines.withTimeoutOrNull(5 * 60_000L) {
            while (viewModel.isAttachmentUploading) kotlinx.coroutines.delay(200)
        }
        share.text?.let { text ->
            try {
                viewModel.sendPlainNote(summary.roomId, text)
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Throwable) {
                val translationFailure = error as? com.redcode.im.androidapp.data.translation.TranslationFailure
                viewModel.showError(appResources.getString(translationFailure?.let { translationFailureRes(it.kind) } ?: R.string.v4_t050_share_send_failed))
            }
        }
        }
    }

    fun receivePastedContent(content: TransferableContent): TransferableContent? {
        if (content.source != TransferableContent.Source.Clipboard && content.source != TransferableContent.Source.Keyboard) return content
        if (!content.hasMediaType(MediaType.Image)) return content
        val items = mutableListOf<Pair<Uri?, Boolean>>()
        content.consume { item ->
            items.add(item.uri to (item.text != null))
            false
        }
        val uris = pastedImageUriCandidates(items)
        if (uris.isEmpty()) return content
        if (uris.size != 1) {
            viewModel.showError(resources.getString(R.string.paste_image_single))
            return content
        }
        val remaining = content.consume { item -> item.uri == uris.single() && item.text == null }
        if (pastedImage != null || readingPastedImage || preparingPastedImage || viewModel.isAttachmentUploading || uiState.editingMessageId != null) {
            viewModel.showError(resources.getString(R.string.paste_image_busy))
            return remaining
        }
        readingPastedImage = true
        pasteScope.launch {
            try {
                val policy = viewModel.policyForPastedImage()
                val image = readPastedImage(context, uris.single(), policy)
                pastedImage = image
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                val message = when (error) {
                    is PastedImageTooLargeException -> resources.getString(R.string.paste_image_too_large)
                    is PastedImageEmptyException, is IllegalArgumentException -> resources.getString(R.string.paste_image_invalid)
                    else -> error.message ?: resources.getString(R.string.attachment_read_failed)
                }
                viewModel.showError(message)
            } finally {
                content.platformTransferableContent
                readingPastedImage = false
            }
        }
        return remaining
    }

    fun sendPastedImage() {
        val image = pastedImage ?: return
        if (preparingPastedImage) return
        val snapshot = viewModel.beginPastedImagePreparation() ?: return
        preparingPastedImage = true
        pasteScope.launch {
            var localFile: File? = null
            var handedOff = false
            try {
                val extension = when (image.mime) {
                    "image/jpeg" -> "jpg"
                    "image/gif" -> "gif"
                    "image/webp" -> "webp"
                    "image/heic" -> "heic"
                    else -> "png"
                }
                val prepared = prepareImageForSend(image.bytes, "pasted-${System.currentTimeMillis()}.$extension", image.mime, original = sendOriginalImages)
                val fileName = prepared.fileName
                val sendBytes = prepared.bytes
                val sendMime = prepared.mime ?: image.mime
                withContext(Dispatchers.IO) {
                    localFile = cachePickedAttachment(File(context.noBackupFilesDir, "redcode-pasted-pending"), fileName, sendBytes)
                }
                val thumbnailDirectory = File(checkNotNull(localFile).parentFile, "thumbnail")
                val thumbnail = ImageThumbnailExtractor.extract(sendBytes, thumbnailDirectory)
                    ?: error(resources.getString(R.string.thumbnail_generation_failed))
                val cached = checkNotNull(localFile)
                viewModel.endPastedImagePreparation()
                viewModel.uploadAndSendAttachment(
                    file = AttachmentUploadPayload(bytes = sendBytes, fileName = fileName, mime = sendMime, width = prepared.width, height = prepared.height, localPath = cached.absolutePath, videoThumbnail = thumbnail),
                    type = MessagePartType.Image,
                    snapshot = snapshot,
                    requirePolicy = true,
                    onAccepted = {
                        pastedImage = null
                        preparingPastedImage = false
                    },
                    onNotAccepted = {
                        cached.parentFile?.deleteRecursively()
                        preparingPastedImage = false
                    },
                    onUnknown = { preparingPastedImage = false },
                )
                handedOff = true
            } catch (cancelled: kotlinx.coroutines.CancellationException) {
                throw cancelled
            } catch (error: Exception) {
                viewModel.showError(error.message ?: resources.getString(R.string.attachment_read_failed))
            } finally {
                if (!handedOff) {
                    viewModel.endPastedImagePreparation()
                    localFile?.parentFile?.deleteRecursively()
                    preparingPastedImage = false
                }
            }
        }
    }

    // 015 FR-021/FR-022 视口已读：只在前台（RESUMED）且首屏定位完成后，按视口内最新的他人消息上报；
    // 停在历史位置时视口下方的新消息不标已读，退到后台取消收集，回到前台只补报当时视口里的消息。
    val viewportMessagesById = remember(uiState.messages) { uiState.messages.associateBy { it.id } }
    val currentViewportMessages by rememberUpdatedState(viewportMessagesById)
    val viewportReadMinPx = with(LocalDensity.current) { 32.dp.roundToPx() }
    LaunchedEffect(viewModel, lifecycleOwner, isEntryTransitionSettled) {
        if (!isEntryTransitionSettled) return@LaunchedEffect
        lifecycleOwner.lifecycle.repeatOnLifecycle(Lifecycle.State.RESUMED) {
            viewModel.observeViewportReads(
                snapshotFlow {
                    if (initialTimelinePhase != InitialTimelinePhase.Revealed) return@snapshotFlow null
                    val layout = listState.layoutInfo
                    val byId = currentViewportMessages
                    com.redcode.im.androidapp.feature.chat.v4.v4ViewportReadTarget(
                        visible = layout.visibleItemsInfo.map { com.redcode.im.androidapp.feature.chat.v4.V4VisibleItem(it.key, it.offset, it.size) },
                        viewportStart = layout.viewportStartOffset,
                        viewportEnd = layout.viewportEndOffset,
                        minVisiblePx = viewportReadMinPx,
                        currentUserId = viewModel.currentUserIdForUi,
                        messageFor = { key -> (key as? String)?.let(byId::get) },
                    )
                },
            )
        }
    }
    LaunchedEffect(uiState.isInitialMessagesLoading, uiState.initialMessagesError, uiState.messages.isEmpty()) {
        initialTimelinePhase =
            nextInitialTimelinePhase(
                current = initialTimelinePhase,
                isLoading = uiState.isInitialMessagesLoading,
                hasError = uiState.initialMessagesError != null,
                messagesEmpty = uiState.messages.isEmpty(),
            )
    }
    // 首屏刷新失败后连接恢复（顶栏的连接提示从显示变为消失）：自动再刷一次，不用手点“重试”。
    // 只在连接状态变化时触发：进入页面时连接本来就正常的失败（例如服务端报错）不自动重试，失败也不循环重试。
    val initialMessagesFailed by rememberUpdatedState(uiState.initialMessagesError != null)
    var previousConnectionBanner by remember { mutableStateOf(connectionBanner) }
    LaunchedEffect(connectionBanner) {
        val previous = previousConnectionBanner
        previousConnectionBanner = connectionBanner
        if (shouldRetryInitialMessagesOnConnectionChange(previous, connectionBanner, initialMessagesFailed)) {
            viewModel.retryInitialMessages()
        }
    }
    LaunchedEffect(initialHighlightMessageId) {
        initialHighlightMessageId?.let { messageId ->
            viewModel.highlightMessage(messageId)
            onHighlightConsumed()
        }
    }
    DisposableEffect(viewModel, resolvedAudioRecorder) {
        onDispose {
            resolvedAudioRecorder.cancel()
            viewModel.releaseAudio()
        }
    }
    // 聊天正文字号：v4 外观的字号档位（13/15/17/19sp）再乘以 v3 会话设置里的缩放，两处设置都继续生效。
    val messageFontSize = (V4Theme.typography.message.fontSize.value * uiState.chatPreferences.fontScale).sp
    val density = LocalDensity.current
    val composerPanel =
        when {
            uiState.isEmojiPanelVisible || uiState.isStickerPanelVisible -> "emoji"
            showMorePanel -> "more"
            else -> null
        }
    // 键盘 / 表情面板改变时间线高度时不需要补滚：倒排列表以底边为起点，内容跟着输入栏一起上移。
    val backgroundOption = chatBackgroundOption(uiState.chatPreferences.backgroundKey)
    // 默认是 v4 壁纸（渐变 + 纹样）；用户在会话“聊天设置”里选了纯色背景时用那个颜色。
    val customBackgroundColor = chatTimelineBackgroundColor(backgroundOption)
    val wallpaperModifier =
        if (customBackgroundColor != null) Modifier.background(customBackgroundColor) else Modifier.v4ChatWallpaper(v4Colors, com.redcode.im.androidapp.ui.v4.V4Theme.appearance.wallpaperId)
    val voiceTranscriptionBlurActive =
        uiState.voiceTranscription.phase != VoiceTranscriptionPhase.Idle &&
            Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
    // 019 FR-031：自动下载。会话级“自动下载”开启时照旧全部下载；否则按设备级矩阵（网络 × 会话类型 × 媒体类型 + 大小上限）。
    val autoDownloadStore = remember(context) { com.redcode.im.androidapp.data.preferences.SharedPreferencesAutoDownloadPreferenceStore.get(context) }
    val autoDownloadPrefs by autoDownloadStore.state.collectAsStateWithLifecycle()
    val messageIdsKey = remember(uiState.messages) { uiState.messages.map { it.id } }
    LaunchedEffect(messageIdsKey, uiState.chatPreferences.autoDownloadMedia, autoDownloadPrefs) {
        delay(500)
        val attachments = uiState.messages.filterNot { it.isDeleted && it.retainedNotice == null }.flatMap { it.parts }.mapNotNull { it.attachment }
        if (uiState.chatPreferences.autoDownloadMedia) {
            viewModel.autoDownloadMissingAttachments(attachments)
        } else {
            val network = com.redcode.im.androidapp.data.preferences.AutoDownloadPolicy.currentNetwork(context)
            val roomType =
                if (summary.roomType == ChatRoomType.Group) {
                    com.redcode.im.androidapp.data.preferences.AutoDownloadRoomType.Group
                } else {
                    com.redcode.im.androidapp.data.preferences.AutoDownloadRoomType.Direct
                }
            val allowed =
                attachments.filter { attachment ->
                    val mediaType = com.redcode.im.androidapp.data.preferences.AutoDownloadPolicy.mediaType(attachment.mime, attachment.name)
                    // 语音不在矩阵内（返回 null），按设计随消息自动加载。
                    mediaType == null ||
                        com.redcode.im.androidapp.data.preferences.AutoDownloadPolicy.shouldAutoDownload(network, roomType, mediaType, attachment.size, autoDownloadPrefs)
                }
            if (allowed.isNotEmpty()) viewModel.autoDownloadMissingAttachments(allowed)
        }
    }

    Box(modifier = Modifier.fillMaxSize()) {
        Column(
            modifier =
                Modifier
                    .fillMaxSize()
                    .then(wallpaperModifier)
                    .imePadding()
                    .then(
                        if (voiceTranscriptionBlurActive) {
                            Modifier.blur(5.dp)
                        } else {
                            Modifier
                        },
                    )
                    .testTag("chat-detail")
                    .semantics { testTagsAsResourceId = true },
        ) {
            val presenceNow = com.redcode.im.androidapp.ui.components.rememberTickingNow()
            val presenceSubtitle =
                if (summary.roomType == ChatRoomType.Direct) {
                    com.redcode.im.androidapp.ui.components.presenceSubtitle(peerPresence, presenceNow)
                } else {
                    null
                }
            val profileAdminOnlyForHeader by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
            // 副标题：私聊为在线状态；群聊为成员数（在线人数需要全体成员的在线状态，现有数据没有，不显示）。
            val typingNames =
                uiState.typingUserIds.mapNotNull { userId ->
                    uiState.groupMembers.firstOrNull { it.userId == userId }
                        ?.let { friendAwareSenderName(userId, it.displayName, friendRemarks) }
                        ?.takeIf { it.isNotBlank() }
                }
            val typingPlain = appString(R.string.chat_typing_status)
            val typingNamedFormat = appString(R.string.chat_typing_status_named, "\u0000")
            val typingText =
                if (summary.roomType == ChatRoomType.Favorite) {
                    null
                } else {
                    typingSubtitle(
                        names = typingNames,
                        typingCount = uiState.typingUserIds.size,
                        isGroup = summary.roomType == ChatRoomType.Group,
                        plain = typingPlain,
                        named = { token -> typingNamedFormat.replace("\u0000", token) },
                    )
                }
            val headerSubtitle =
                typingText ?: when (summary.roomType) {
                    ChatRoomType.Direct -> presenceSubtitle?.let { com.redcode.im.androidapp.ui.components.presenceSubtitleText(it) }
                    ChatRoomType.Group ->
                        (groupMemberCount ?: uiState.groupMembers.size)
                            .takeIf { it > 0 && v4GroupMemberCountVisible(profileAdminOnlyForHeader, uiState.myGroupRole) }
                            ?.let { appPlural(R.plurals.v4_t052_pl_members, it, it) }
                    ChatRoomType.Favorite -> null
                }
            val headerTitle =
                when (summary.roomType) {
                    ChatRoomType.Favorite -> appString(R.string.favorite_chat)
                    ChatRoomType.Direct -> friendAwareSenderName(summary.friendUserId, summary.title, friendRemarks)
                    ChatRoomType.Group -> summary.title
                }
            // 顶栏区（顶栏 + 设置条 / 群公告 / 置顶条）：量出高度，长按菜单的遮罩从它下面开始（原型 `.dim` 在聊天正文里）。
            Column(Modifier.fillMaxWidth().onSizeChanged { headerHeightPx = it.height }) {
            val activeSelection = selection
            when {
                activeSelection != null ->
                    V4SelectionTopBar(count = activeSelection.count, onCancel = { selection = null })
                showSearch ->
                    V4ChatSearchTopBar(
                        query = chatSearch.query,
                        onQueryChange = { chatSearch = chatSearch.withQuery(it) },
                        onSearch = { focusManager.clearFocus() },
                        onCancel = {
                            focusManager.clearFocus()
                            showSearch = false
                            chatSearch = V4ChatSearchState()
                        },
                    )
                else ->
                    V4ChatTopBar(
                        title = headerTitle,
                        subtitle = headerSubtitle,
                        subtitleAccent = typingText != null || presenceSubtitle?.isOnline == true,
                        muted = summary.isMuted,
                        backUnreadLabel = v4BackUnreadLabel(otherUnreadChatCount),
                        onBack = onBack,
                        onOpenInfo = onOpenConversationDetail,
                        subtitleModifier = Modifier.testTag("chat-header-presence"),
                        connectionText = com.redcode.im.androidapp.feature.chat.v4.v4ConnectionBannerText(connectionBanner),
                        avatar = {
                            val isRoom = summary.roomType != ChatRoomType.Direct
                            V4CachedAvatar(
                                kind = if (isRoom) CachedAvatarKind.Room else CachedAvatarKind.User,
                                entityId = if (isRoom) summary.roomId else summary.friendUserId,
                                objectKey = summary.avatarObjectKey,
                                avatarUrl = summary.avatarUrl,
                                name = headerTitle,
                                token = accessToken,
                                avatarCacheRepository = avatarCacheRepository,
                                size = 36.dp,
                                saved = summary.roomType == ChatRoomType.Favorite,
                                modifier = Modifier.testTag("chat-header-avatar"),
                            )
                        },
                    )
            }
            // 会话内“聊天设置”条与群公告条挂在顶栏下方（铺底色）；置顶条在下（搜索时隐藏，同原型）。
            Column(Modifier.fillMaxWidth().background(v4Colors.bg)) {
            if (showChatSettings) {
                ChatSettingsBar(
                    backgroundLabel = backgroundOption?.label ?: appString(R.string.default_chat_background),
                    fontScale = uiState.chatPreferences.fontScale,
                    enterToSend = uiState.chatPreferences.enterToSend,
                    autoDownloadMedia = uiState.chatPreferences.autoDownloadMedia,
                    onCycleBackground = viewModel::cycleChatBackground,
                    onCycleFontScale = viewModel::cycleFontScale,
                    onToggleEnterToSend = viewModel::toggleEnterToSend,
                    onToggleAutoDownloadMedia = viewModel::toggleAutoDownloadMedia,
                    onClose = { showChatSettings = false },
                )
            }
            if (summary.roomType == ChatRoomType.Group) {
                uiState.announcement?.let { announcement ->
                    GroupAnnouncementBar(content = announcement.content, onOpen = onOpenAnnouncement)
                }
            }
            // 019 FR-015：对方已注销——顶部常驻提示。
            if (peerAccountDeleted) V4PeerAccountDeletedBanner()
            if (peerRemovedYou) com.redcode.im.androidapp.feature.chat.v4.V4PeerRemovedBanner()
            if (!showSearch) {
                val pinned = uiState.pinnedMessages
                pinCarousel.current(pinned)?.let { current ->
                    V4PinnedBar(
                        count = pinned.size,
                        carousel = pinCarousel,
                        preview = pinnedBarPreview(current),
                        jumping = uiState.isJumpingToMessage,
                        onJump = {
                            val (target, next) = pinCarousel.advance(pinned)
                            pinCarousel = next
                            target?.let { viewModel.jumpToMessage(it.id) }
                        },
                        onOpenList = { showPinnedMessagesSheet = true },
                    )
                }
            }
            }
            }
            val menuBlur = actionSheetMessageId != null && Build.VERSION.SDK_INT >= Build.VERSION_CODES.S
            Box(
                modifier =
                    Modifier
                        .weight(1f)
                        .fillMaxWidth()
                        .then(if (menuBlur) Modifier.blur(6.dp) else Modifier)
                        .testTag("message-timeline-host"),
            ) {
                CompositionLocalProvider(LocalChatTextActions provides textEntityHost.actions) {
                MessageTimeline(
                    messages = uiState.messages,
                    currentUserId = viewModel.currentUserIdForUi,
                    summary = summary,
                    messageFontSize = messageFontSize,
                    uiState = uiState,
                    viewModel = viewModel,
                    onOpenMessageActions = { actionSheetMessageId = it },
                    onOpenMessageReads = openReads,
                    senderContactFor = senderContactFor,
                    selection = selection,
                    onToggleSelect = { message -> selection = selection?.toggle(message) },
                    searchQuery = if (showSearch) chatSearch.searchedQuery else null,
                    searchCurrentId = if (showSearch) chatSearch.currentId else null,
                    onOpenAnnouncement = onOpenAnnouncement,
                    // 011 T052：空会话问候大表情可点发送（收藏夹、对方已注销 / 删除你、群内不可发言时不显示）。
                    greetingEnabled =
                        summary.roomType != ChatRoomType.Favorite && !peerAccountDeleted && !peerRemovedYou &&
                            uiState.groupComposerBlock == null && selection == null,
                    onOpenSenderContact = { action ->
                        when (action) {
                            is GroupMemberTapAction.OpenCard -> memberContactTarget = action.target
                            GroupMemberTapAction.Restricted -> chatInfoToast = memberRestrictedText
                        }
                    },
                    listState = listState,
                    jumpToMessageRequest = jumpToMessageRequest,
                    highlightedMessageId = uiState.highlightedMessageId,
                    composerPanel = composerPanel,
                    onPreviewMedia = { items, index ->
                        mediaPreview = MediaPreviewRequest(items = items, initialIndex = index)
                        // U5：媒体查看路径活跃时标记消息 key（定位媒体闪退）
                        CrashLog.instance.setActiveMediaKey(items[index].attachment.key)
                    },
                    onInitialBottomPositioned = { aligned ->
                        // 本机有消息就显示，不看网络刷新是否成功（失败时顶栏有连接状态提示）。
                        initialTimelinePhase =
                            if (aligned) InitialTimelinePhase.Revealed else InitialTimelinePhase.Failure
                    },
                    accessToken = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    modifier =
                        Modifier
                            .matchParentSize()
                            .alpha(if (initialTimelinePhase == InitialTimelinePhase.Revealed) 1f else 0f)
                            .pointerInput(Unit) {
                                detectTapGestures {
                                    focusManager.clearFocus()
                                    viewModel.closeComposerPanels()
                                    showMorePanel = false
                                }
                            },
                )
                }
                if (showSearch && chatSearch.status == V4ChatSearchState.Status.None) {
                    V4ChatSearchNoneCard(Modifier.align(Alignment.Center))
                }
                // 011 T046：上翻离开底部后常驻“回到底部”，角标为离开期间对方发来的新消息数。
                val timelineAtBottom by remember(listState) {
                    derivedStateOf {
                        com.redcode.im.androidapp.feature.chat.v4.v4TimelineAtBottom(
                            totalItems = listState.layoutInfo.totalItemsCount,
                            firstVisibleIndex = listState.firstVisibleItemIndex,
                            firstVisibleScrollOffset = listState.firstVisibleItemScrollOffset,
                            tolerancePx = with(density) { 48.dp.roundToPx() },
                        )
                    }
                }
                // 015 FR-023：角标为会话当前未读数（随视口已读递减）；有未读时第一次点击跳到第一条未读，再点到底部。
                val liveRoomSummary by viewModel.liveSummary.collectAsStateWithLifecycle()
                val scrollDownCount = liveRoomSummary?.unreadCount?.coerceAtLeast(0) ?: 0
                var jumpedToFirstUnread by remember(viewModel) { mutableStateOf(false) }
                // 新消息进列表到跟随滚动开始之间有一两帧不在底部：离开底部要持续一小段时间才显示按钮，回到底部立即收起。
                var awayFromBottom by remember(viewModel) { mutableStateOf(false) }
                LaunchedEffect(timelineAtBottom) {
                    if (timelineAtBottom) {
                        jumpedToFirstUnread = false
                        awayFromBottom = false
                    } else {
                        delay(SCROLL_DOWN_SHOW_DELAY_MS)
                        awayFromBottom = true
                    }
                }
                val scrollDownVisible =
                    com.redcode.im.androidapp.feature.chat.v4.v4ScrollDownVisible(
                        revealed = initialTimelinePhase == InitialTimelinePhase.Revealed && uiState.messages.isNotEmpty(),
                        searching = showSearch,
                        atBottom = !awayFromBottom,
                        // 窗口已接上最新消息时按普通的“是否在底部”判断，停在最新一条上不再显示按钮。
                        viewingContext = uiState.isViewingMessageContext && !uiState.isContextJoinedLive,
                    )
                if (scrollDownVisible) {
                    Box(
                        Modifier
                            .align(Alignment.BottomEnd)
                            .padding(end = 12.dp, bottom = 12.dp),
                    ) {
                        // 原型 `.scroll-down.glass`：44dp 玻璃圆钮。
                        V4ComposerRoundButton(
                            icon = R.drawable.v4_ic_down,
                            contentDescription = appString(R.string.back_to_latest_messages),
                            onClick = {
                                // 查看跳转上下文时先回到最新消息（上下文窗口里找不到真正的第一条未读，复核 #6）。
                                val firstUnreadId =
                                    if (scrollDownCount > 0 && !jumpedToFirstUnread && !uiState.isViewingMessageContext) {
                                        viewModel.firstUnreadMessageId(uiState.messages)
                                    } else {
                                        null
                                    }
                                if (com.redcode.im.androidapp.feature.chat.v4.v4ScrollDownShouldJumpToFirstUnread(scrollDownCount, jumpedToFirstUnread, firstUnreadId)) {
                                    jumpedToFirstUnread = true
                                    jumpToMessageRequest = TimelineJumpRequest(firstUnreadId!!, (jumpToMessageRequest?.nonce ?: 0L) + 1)
                                } else if (uiState.isViewingMessageContext) {
                                    viewModel.returnToLatestMessages()
                                } else {
                                    scope.launch {
                                        listState.animateScrollToItem(0)
                                    }
                                }
                            },
                            modifier = Modifier.padding(top = 8.dp).testTag("back-to-latest-messages"),
                        )
                        if (scrollDownCount > 0) {
                            // 原型 `.scroll-down .badge`：顶部 -8px 居中的 20dp 角标。
                            com.redcode.im.androidapp.ui.v4.V4Badge(
                                text = com.redcode.im.androidapp.ui.v4.v4BadgeText(scrollDownCount),
                                modifier = Modifier.align(Alignment.TopCenter).testTag("back-to-latest-count"),
                            )
                        }
                    }
                }
                // 024 FR-008：有未读 @ 时，在“回到底部”上方显示“@”按钮（带未读 @ 数），点一下按时间顺序跳到下一条未读 @ 并高亮。
                val unreadMentionCount = liveRoomSummary?.unreadMentionCount?.coerceAtLeast(0) ?: 0
                if (com.redcode.im.androidapp.feature.chat.v4.v4MentionButtonVisible(
                        revealed = initialTimelinePhase == InitialTimelinePhase.Revealed && uiState.messages.isNotEmpty(),
                        searching = showSearch,
                        unreadMentionCount = unreadMentionCount,
                    )
                ) {
                    Box(
                        Modifier
                            .align(Alignment.BottomEnd)
                            // 回到底部按钮（含角标留白共 52dp）可见时叠在它上方，否则落在它的位置。
                            .padding(end = 12.dp, bottom = if (scrollDownVisible) 12.dp + 52.dp + 4.dp else 12.dp),
                    ) {
                        V4ComposerRoundButton(
                            icon = R.drawable.v4_ic_at,
                            contentDescription = appString(R.string.v4_chat_next_unread_mention),
                            onClick = { viewModel.nextUnreadMentionTarget(uiState.messages)?.let(viewModel::jumpToMessage) },
                            modifier = Modifier.padding(top = 8.dp).testTag("jump-to-next-mention"),
                        )
                        com.redcode.im.androidapp.ui.v4.V4Badge(
                            text = com.redcode.im.androidapp.ui.v4.v4BadgeText(unreadMentionCount),
                            modifier = Modifier.align(Alignment.TopCenter).testTag("jump-to-next-mention-count"),
                        )
                    }
                }
                if (initialTimelinePhase != InitialTimelinePhase.Revealed) {
                    Box(
                        modifier =
                            Modifier
                                .fillMaxSize()
                                .testTag("initial-message-loading"),
                        contentAlignment = Alignment.Center,
                    ) {
                        Box(
                            Modifier
                                .matchParentSize()
                                .clickable(
                                    interactionSource = initialOverlayInteractionSource,
                                    indication = null,
                                    onClick = {},
                                )
                                .testTag("initial-message-input-blocker"),
                        )
                        when {
                            !isEntryTransitionSettled -> Unit
                            initialTimelinePhase == InitialTimelinePhase.Failure ->
                                Column(
                                    Modifier
                                        .padding(horizontal = 32.dp)
                                        .v4ComposerGlass(v4Colors, RoundedCornerShape(24.dp))
                                        .padding(horizontal = 20.dp, vertical = 18.dp),
                                    horizontalAlignment = Alignment.CenterHorizontally,
                                ) {
                                    Text(
                                        text = uiState.initialMessagesError ?: appString(R.string.message_position_failed),
                                        style = V4Theme.typography.sm,
                                        color = v4Colors.danger,
                                        textAlign = TextAlign.Center,
                                    )
                                    Spacer(Modifier.height(10.dp))
                                    com.redcode.im.androidapp.ui.v4.V4Button(
                                        text = appString(R.string.retry),
                                        onClick = {
                                            initialTimelinePhase = InitialTimelinePhase.Loading
                                            viewModel.retryInitialMessages()
                                        },
                                        modifier = Modifier.testTag("retry-initial-messages"),
                                    )
                                }
                            else -> com.redcode.im.androidapp.ui.v4.V4Spinner(Modifier.testTag("initial-message-spinner"), size = 28.dp, strokeWidth = 2.5.dp)
                        }
                    }
                }
            }
            val selectionNow = selection
            if (selectionNow != null) {
                // 多选：底栏“转发 / 复制 / 删除”替换输入栏（原型 `.selbar.glass`）。
                val selectedMessages = selectionNow.selected(uiState.messages)
                V4SelectionBar(
                    actions =
                        V4MessageSelection.actions(
                            selectedMessages,
                            viewModel.currentUserIdForUi,
                            summary.roomType,
                        ) { message ->
                            canRecallOthersMessage(uiState.myGroupRole, summary.roomType, message.senderId, viewModel.currentUserIdForUi, uiState.groupOwnerId)
                        },
                    onForward = { forwardMessages = selectedMessages },
                    onCopy = {
                        V4MessageSelection.copyText(selectedMessages)?.let(textEntityHost.actions.copyText)
                        selection = null
                    },
                    onDelete = {
                        deleteForPeer = false
                        pendingMessageDelete = selectedMessages.map { it.id }
                    },
                    onRecall = { pendingRecall = selectedMessages.map { it.id } },
                    onFavorite = {
                        val ids = selectedMessages.map { it.id }
                        selection = null
                        viewModel.favoriteMessages(ids) { favorited, failed ->
                            chatInfoToast =
                                if (failed == 0) {
                                    AppText.plural(R.plurals.v4_t052_pl_favorited_count, favorited, favorited)
                                } else {
                                    AppText.plural(R.plurals.v4_t052_pl_favorite_partial, failed, failed)
                                }
                        }
                    },
                )
            } else if (peerAccountDeleted && !showSearch) {
                // 019 FR-015：对方已注销，输入框禁用（不能发消息、语音、附件）。
                V4PeerAccountDeletedComposer()
            } else if (summary.roomType == ChatRoomType.Group && uiState.groupComposerBlock != null && !showSearch) {
                // 011 T044 / T045：已被移出群、全员禁言（非群主 / 管理员）或本人被禁言：输入栏换成说明，随实时事件更新。
                V4GroupComposerBlocked(uiState.groupComposerBlock!!)
            } else if (peerRemovedYou && !showSearch) {
                com.redcode.im.androidapp.feature.chat.v4.V4PeerRemovedComposer(onDeleteChat = { confirmDeletePeerRemovedChat = true })
            } else if (showSearch) {
                V4ChatSearchDock(
                    state = chatSearch,
                    onOlder = {
                        chatSearch = chatSearch.older()
                        chatSearch.currentId?.let(viewModel::jumpToMessage)
                    },
                    onNewer = {
                        chatSearch = chatSearch.newer()
                        chatSearch.currentId?.let(viewModel::jumpToMessage)
                    },
                )
            } else {
            // 输入栏上方的提示条（原型 `.cbar.glass`：编辑、引用、准备中、待发送图片、附件状态不确定）浮在壁纸上；
            // 麦克风权限提示条沿用通用权限组件（铺底色）。
            microphonePermissionState.prompt?.let { prompt ->
                Box(Modifier.fillMaxWidth().background(v4Colors.bg)) {
                PermissionRecoveryBanner(
                    prompt = prompt,
                    testTagPrefix = "microphone-permission",
                    onAction = {
                        if (prompt.opensAppSettings) {
                            context.openAppSettings()
                        } else {
                            microphonePermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
                        }
                    },
                    onDismiss = {
                        microphonePermissionState = microphonePermissionState.dismissPrompt()
                    },
                )
                }
            }
            Column(
                Modifier.fillMaxWidth().padding(horizontal = 10.dp),
                verticalArrangement = Arrangement.spacedBy(6.dp),
            ) {
            uiState.editingMessageId?.let { editingMessageId ->
                MessageEditBar(
                    draft = uiState.editDraft,
                    onDraftChange = viewModel::onEditDraftChange,
                    onCancel = viewModel::cancelEditMessage,
                    onSave = viewModel::saveMessageEdit,
                    messageId = editingMessageId,
                )
            }
            if (preparingPickedAttachment) {
                V4ComposerContextBar(
                    icon = R.drawable.v4_ic_upload,
                    title = appString(R.string.upload_preparing),
                    modifier = Modifier.testTag("attachment-preparing"),
                ) {
                    V4ChatLinearProgress(fraction = null, modifier = Modifier.padding(top = 6.dp, end = 8.dp))
                }
            }
            uiState.quotedMessage?.let { quote ->
                QuotedMessagePreview(
                    quote = quote,
                    onCancel = viewModel::clearQuote,
                )
            }
            if (sendTranslation.visible) {
                SendTranslationBar(
                    state = sendTranslation,
                    onToggle = viewModel::setSendTranslationOn,
                    // 编辑已发消息时输入框是另一块，“译到输入框”只用于主输入框。
                    onTranslateToInput = if (uiState.editingMessageId == null) ({ viewModel.translateDraftToInput() }) else null,
                    canTranslateToInput = viewModel.composerState.text.isNotBlank(),
                )
            }
            if (sendTranslation.needsDisclosure) {
                TranslationDisclosureDialog(
                    onConfirm = viewModel::confirmSendTranslationDisclosure,
                    onDismiss = viewModel::dismissSendTranslationDisclosure,
                )
            }
            if (showPollDialog) CreatePollDialog(viewModel) { showPollDialog = false }
            pastedImage?.let { image ->
                PastedImageBar(
                    preview = image.preview,
                    sizeBytes = image.bytes.size.toLong(),
                    sendOriginal = sendOriginalImages,
                    onSendOriginalChange = { sendOriginalImages = it },
                    preparing = preparingPastedImage,
                    removeEnabled = !preparingPastedImage && uiState.uncertainAttachmentId == null,
                    onRemove = { pastedImage = null },
                )
            }
            uiState.uncertainAttachmentId?.let { messageId ->
                V4ComposerContextBar(
                    icon = R.drawable.v4_ic_alert,
                    title = appString(R.string.attachment_acceptance_unknown, messageId),
                    titleColor = v4Colors.danger,
                    modifier = Modifier.testTag("attachment-acceptance-unknown"),
                    leading = { V4Icon(R.drawable.v4_ic_alert, contentDescription = null, tint = v4Colors.danger) },
                    trailing = {
                        com.redcode.im.androidapp.ui.v4.V4Button(
                            text = appString(R.string.attachment_check_status),
                            onClick = viewModel::reconcileUncertainAttachment,
                            kind = com.redcode.im.androidapp.ui.v4.V4ButtonKind.Text,
                            enabled = !uiState.isUploadingAttachment && !uiState.isReconcilingAttachment,
                            modifier = Modifier.testTag("attachment-acceptance-reconcile"),
                        )
                    },
                )
            }
            }
            ChatComposer(
                inputState = viewModel.composerState,
                canMentionAll = canMentionAll(uiState.myGroupRole, summary.roomType),
                mentionRoomType = summary.roomType,
                mentionMembers = uiState.groupMembers,
                mentionSelfUserId = viewModel.currentUserIdForUi,
                mentionAvatar = { member ->
                    V4CachedAvatar(
                        kind = CachedAvatarKind.User,
                        entityId = member.userId,
                        objectKey = member.avatarObjectKey,
                        avatarUrl = member.avatarUrl,
                        name = member.displayName,
                        token = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        size = 28.dp,
                    )
                },
                enterToSend = uiState.chatPreferences.enterToSend,
                isUploadingAttachment = uiState.isUploadingAttachment || uiState.uncertainAttachmentId != null || readingPastedImage || preparingPastedImage || preparingPickedAttachment,
                hasPastedImage = pastedImage != null,
                onReceiveContent = ::receivePastedContent,
                isEmojiPanelVisible = uiState.isEmojiPanelVisible,
                isStickerPanelVisible = uiState.isStickerPanelVisible,
                showMorePanel = showMorePanel,
                stickerPacks = uiState.stickerPacks,
                isLoadingStickers = uiState.isLoadingStickers,
                recentEmoji = v4DisplayedRecentEmoji(recentEmojiKeys),
                recentStickers = v4RecentStickers(recentStickerKeys, uiState.stickerPacks),
                onBackspace = viewModel::deleteLastComposerCharacter,
                onSendStickerFromPack = { pack, sticker ->
                    if (!readingPastedImage && !preparingPastedImage) viewModel.sendSticker(sticker, packId = pack.id)
                },
                onAddStickers = onOpenStickers,
                topBar = {
                    V4LinkPreviewComposerBar(
                        draft = linkPreviewDraft,
                        loadCover = viewModel::linkPreviewCover,
                        onDismiss = viewModel::dismissLinkPreview,
                    )
                },
                onToggleEmoji = {
                    showMorePanel = false
                    viewModel.toggleEmojiPanel()
                },
                onToggleSticker = {
                    showMorePanel = false
                    viewModel.toggleStickerPanel()
                    viewModel.loadStickerPacks(force = true)
                },
                onToggleMore = {
                    if (uiState.isEmojiPanelVisible || uiState.isStickerPanelVisible) {
                        viewModel.closeComposerPanels()
                    }
                    showMorePanel = !showMorePanel
                },
                onClosePanels = {
                    showMorePanel = false
                    viewModel.closeComposerPanels()
                },
                onSend = {
                    viewModel.commitComposerComposition()
                    when {
                        !viewModel.canSendComposer || readingPastedImage || preparingPastedImage -> false
                        pastedImage != null -> {
                            sendPastedImage()
                            false
                        }
                        else -> viewModel.sendDraft()
                    }
                },
            onVoiceRecordStart = {
                // v4：直接按住麦克风录音；没有麦克风权限时先申请，本次按下不录。
                if (ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED) {
                    focusManager.clearFocus()
                    showMorePanel = false
                    viewModel.closeComposerPanels()
                    voicePressedAt = SystemClock.uptimeMillis()
                    startVoiceRecording()
                } else {
                    microphonePermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
                }
            },
            onVoiceCancel = { cancelVoiceRecording() },
            onVoiceDrag = { handleVoiceDrag(it) },
            onVoiceRelease = { finishVoiceRecording() },
                isRecordingVoice = isRecordingVoice,
                onInsertEmoji = viewModel::insertEmoji,
                onSendSticker = { sticker ->
                    if (!readingPastedImage && !preparingPastedImage) viewModel.sendSticker(sticker)
                },
            )
            }
        }
        if (voiceOverlayActive && isRecordingVoice) {
            V4VoiceRecordingOverlay(
                startedAtMillis = voiceStartedAtMillis,
                hotZone = voiceZone,
                locked = voiceLocked,
                onZoneBounds = { zone, bounds -> if (bounds == null) voiceZoneBounds.remove(zone) else voiceZoneBounds[zone] = bounds },
                onCancel = { clickVoiceOverlayAction(VoiceReleaseAction.Cancel) },
                onTranscribe = { clickVoiceOverlayAction(VoiceReleaseAction.Transcribe) },
                onSendLocked = { if (voiceMachine.sendLocked() == VoiceRecordingCommand.FinishAndSend) stopVoiceRecordingAndSend() },
            )
        }
        // 转文字的准备 / 识别 / 结果面板（v4 玻璃卡片）：遮罩挡住下层点击。
        AnimatedVisibility(
            visible = voiceOverlayActive && uiState.voiceTranscription.phase != VoiceTranscriptionPhase.Idle,
            enter = fadeIn(tween(180)),
            exit = fadeOut(tween(120)),
            modifier = Modifier.matchParentSize(),
        ) {
            VoiceTranscriptionOverlay(
                transcription = uiState.voiceTranscription,
                onSendTranscription = {
                    voiceOverlayActive = false
                    viewModel.sendVoiceTranscription()
                },
                onCancelSendTranscription = {
                    voiceOverlayActive = false
                    viewModel.dismissVoiceTranscription()
                },
                onDismissTranscription = {
                    voiceOverlayActive = false
                    viewModel.dismissVoiceTranscription()
                },
                modifier = Modifier.matchParentSize(),
            )
        }
        // 附件面板（011 T027 2b，原型 `.att-sheet`）：相册 / 拍照 / 录像 / 文件 / 投票沿用现有能力。
        V4AttachSheet(
            visible = showMorePanel,
            onDismiss = { showMorePanel = false },
            canCreatePoll =
                viewModel.pollRepository != null && canCreatePolls(uiState.myGroupRole, summary.roomType, uiState.memberCanCreatePolls) &&
                    uiState.editingMessageId == null,
            pollAvailable = pollCreationAllowed,
            onRetryPoll = viewModel::retryPollAvailability,
            enabled = !(uiState.isUploadingAttachment || uiState.uncertainAttachmentId != null || readingPastedImage || preparingPastedImage || preparingPickedAttachment),
            sendOriginal = sendOriginalImages,
            onSendOriginalChange = { sendOriginalImages = it },
            onPickGallery = {
                showMorePanel = false
                pickImageAsFile = false
                attachmentLauncher.launch(arrayOf("image/*", "video/*"))
            },
            onTakePhoto = {
                showMorePanel = false
                openCameraCapture(CameraCaptureKind.Photo)
            },
            onRecordVideo = {
                showMorePanel = false
                openCameraCapture(CameraCaptureKind.Video)
            },
            onPickFile = {
                showMorePanel = false
                pickImageAsFile = false
                attachmentLauncher.launch(arrayOf("*/*"))
            },
            onPickImageAsFile = {
                showMorePanel = false
                pickImageAsFile = true
                attachmentLauncher.launch(arrayOf("image/*", "video/*"))
            },
            onCreatePoll = {
                showMorePanel = false
                showPollDialog = true
            },
        )
        // ---------- v4 浮层（011 T027 第二部分 2a） ----------
        val currentUserIdForUi = viewModel.currentUserIdForUi
        val previewBubble: @Composable (ChatMessage) -> Unit = { message ->
            CompositionLocalProvider(LocalChatTextActions provides textEntityHost.actions) {
                MessagePreviewBubble(
                    message = message,
                    currentUserId = currentUserIdForUi,
                    summary = summary,
                    messageFontSize = messageFontSize,
                    uiState = uiState,
                    viewModel = viewModel,
                )
            }
        }
        val menuMessage = actionSheetMessageId?.let { id -> uiState.messages.firstOrNull { it.id == id } }
        LaunchedEffect(actionSheetMessageId, menuMessage == null) {
            menuReadStack = null
            if (actionSheetMessageId != null && menuMessage == null) {
                // 菜单打开期间这条消息被移出时间线（被删除 / 清空）：关闭菜单。
                actionSheetMessageId = null
                return@LaunchedEffect
            }
            val message = menuMessage ?: return@LaunchedEffect
            // 服务端翻译是否可用在打开菜单时确认（一分钟内不重复查询）；群聊同时刷新置顶 / 撤回权限输入。
            viewModel.refreshTranslationAvailability()
            if (summary.roomType == ChatRoomType.Group) viewModel.refreshPinPermission()
            val ownDelivered =
                message.senderId == currentUserIdForUi && message.status == MessageStatus.Sent &&
                    !message.isDeleted && !message.id.startsWith("local-")
            if (summary.roomType == ChatRoomType.Group && ownDelivered) {
                // 打开菜单时拉取已读名单，“N 人已读”+ 最多 5 个头像；失败时只显示“已读详情”。
                // 服务端标记名单不可查看（大群 / 超过 7 天）时不显示人数，菜单项退回“已读详情”。
                menuReadStack =
                    try {
                        viewModel.loadMessageReadList(message.id)
                            .takeUnless { it.showsUnavailableHint }
                            ?.let { V4ReadStack.of(v4ReadersExcludingSender(it.readers, message.senderId)) }
                    } catch (cancelled: kotlinx.coroutines.CancellationException) {
                        throw cancelled
                    } catch (_: Exception) {
                        null
                    }
            }
        }
        menuMessage?.let { message ->
            val dismissMenu = { actionSheetMessageId = null }
            val items =
                v4MessageMenuItems(
                    V4MessageMenuContext(
                        message = message,
                        currentUserId = currentUserIdForUi,
                        roomType = summary.roomType,
                        isFavorited = message.id in uiState.favoritedMessageIds,
                        // 读取 uiState.translation.available，服务端状态变化时菜单会重组。
                        canTranslate = uiState.translation.menuOffered && viewModel.canTranslate(message),
                        translationState = V4TranslationMenuState.of(viewModel.translationFor(message)),
                        canPin = canPinMessages(uiState.myGroupRole, summary.roomType, uiState.memberCanPinMessages),
                        canRecallOthers = canRecallOthersMessage(uiState.myGroupRole, summary.roomType, message.senderId, currentUserIdForUi, uiState.groupOwnerId),
                    ),
                )
            val headerHeight = with(density) { headerHeightPx.toDp() }
            Box(Modifier.matchParentSize().padding(top = headerHeight)) {
                V4MessageMenuOverlay(
                    isOwn = message.senderId == currentUserIdForUi,
                    items = items,
                    readStack = menuReadStack,
                    onReact =
                        if (message.isDeleted) {
                            null
                        } else {
                            { emoji ->
                                dismissMenu()
                                viewModel.toggleReaction(message, emoji)
                            }
                        },
                    onItem = { item ->
                        dismissMenu()
                        when (item) {
                            V4MessageMenuItem.Retry ->
                                if (message.status == MessageStatus.Interrupted) confirmInterruptedRetryId = message.id else viewModel.resendMessage(message.id)
                            V4MessageMenuItem.Reply -> viewModel.quoteMessage(message)
                            V4MessageMenuItem.Copy -> messageCopyText(message)?.let(textEntityHost.actions.copyText)
                            V4MessageMenuItem.Forward -> forwardMessages = listOf(message)
                            V4MessageMenuItem.Favorite, V4MessageMenuItem.Unfavorite -> viewModel.toggleFavorite(message)
                            V4MessageMenuItem.Translate ->
                                if (viewModel.beginTranslate()) {
                                    translatePickerMessageId = message.id
                                } else {
                                    chatInfoToast = AppText.string(R.string.v4_translate_unavailable_retry)
                                }
                            V4MessageMenuItem.HideTranslation, V4MessageMenuItem.ShowTranslation -> viewModel.toggleTranslationCollapsed(message.id)
                            V4MessageMenuItem.Reads, V4MessageMenuItem.ReadTime -> readsMessage = message
                            V4MessageMenuItem.Pin, V4MessageMenuItem.Unpin -> viewModel.toggleMessagePinned(message)
                            V4MessageMenuItem.Edit -> viewModel.startEditMessage(message)
                            V4MessageMenuItem.Select -> {
                                focusManager.clearFocus()
                                viewModel.closeComposerPanels()
                                showMorePanel = false
                                selection = V4MessageSelection().toggle(message)
                            }
                            V4MessageMenuItem.Recall -> pendingRecall = listOf(message.id)
                            V4MessageMenuItem.Delete -> {
                                deleteForPeer = false
                                pendingMessageDelete = listOf(message.id)
                            }
                        }
                    },
                    onDismiss = dismissMenu,
                    readAvatar = { reader, size ->
                        V4CachedAvatar(
                            kind = CachedAvatarKind.User,
                            entityId = reader.userId,
                            objectKey = reader.avatarObjectKey,
                            avatarUrl = reader.avatarUrl,
                            name = friendAwareSenderName(reader.userId, reader.displayName, friendRemarks),
                            token = accessToken,
                            avatarCacheRepository = avatarCacheRepository,
                            size = size,
                        )
                    },
                ) {
                    previewBubble(message)
                }
            }
        }
        // 置顶列表（原型 `pinsSheet`）：“n 条置顶消息”+“全部取消”，壁纸上按气泡样式列出；点按跳转，长按取消置顶。
        val pinnedForSheet = uiState.pinnedMessages
        val canUnpinMessages = canPinMessages(uiState.myGroupRole, summary.roomType, uiState.memberCanPinMessages)
        LaunchedEffect(showPinnedMessagesSheet, pinnedForSheet.isEmpty()) {
            if (showPinnedMessagesSheet && pinnedForSheet.isEmpty()) showPinnedMessagesSheet = false
        }
        V4Sheet(visible = showPinnedMessagesSheet && pinnedForSheet.isNotEmpty(), onDismiss = { showPinnedMessagesSheet = false }) {
            Row(
                Modifier.fillMaxWidth().padding(start = 16.dp, end = 16.dp, top = 6.dp, bottom = 10.dp).testTag("pinned-messages-sheet"),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    appPlural(R.plurals.v4_t052_pl_pinned_messages, pinnedForSheet.size, pinnedForSheet.size),
                    style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                    color = v4Colors.text,
                    modifier = Modifier.weight(1f),
                )
                if (canUnpinMessages) {
                    Box(
                        Modifier
                            .height(36.dp)
                            .background(v4Colors.roundButtonFill, RoundedCornerShape(18.dp))
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) { confirmUnpinAll = true }
                            .padding(horizontal = 14.dp)
                            .testTag("pinned-unpin-all"),
                        contentAlignment = Alignment.Center,
                    ) {
                        Text(appString(R.string.v4_chat_unpin_all), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium), color = v4Colors.danger)
                    }
                }
            }
            val sheetMaxHeight = (LocalConfiguration.current.screenHeightDp * 0.6f).dp
            Column(
                Modifier
                    .fillMaxWidth()
                    .heightIn(min = 200.dp, max = sheetMaxHeight)
                    .then(wallpaperModifier)
                    .verticalScroll(rememberScrollState())
                    .padding(top = 6.dp, bottom = 30.dp),
            ) {
                pinnedForSheet.forEach { pinned ->
                    Box(
                        Modifier
                            .fillMaxWidth()
                            .combinedClickable(
                                interactionSource = remember { MutableInteractionSource() },
                                indication = null,
                                onClick = {
                                    showPinnedMessagesSheet = false
                                    viewModel.jumpToMessage(pinned.id)
                                },
                                onLongClick = if (canUnpinMessages) ({ viewModel.toggleMessagePinned(pinned) }) else null,
                            )
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                            .testTag("pinned-message-${pinned.id}"),
                    ) {
                        previewBubble(pinned)
                    }
                }
            }
        }
        V4Alert(
            visible = confirmUnpinAll,
            title = appString(R.string.v4_chat_unpin_all_title),
            text = appString(R.string.v4_chat_unpin_all_body, pinnedForSheet.size),
            confirmLabel = appString(R.string.v4_chat_unpin_all),
            danger = true,
            confirmTestTag = "pinned-unpin-all-confirm",
            onConfirm = {
                showPinnedMessagesSheet = false
                pinCarousel = V4PinnedCarousel()
                viewModel.unpinAll(pinnedForSheet) { failed ->
                    chatInfoToast = if (failed == 0) resources.getString(R.string.v4_chat_unpinned_all) else resources.getString(R.string.g1_unpin_failed)
                }
            },
            onDismiss = { confirmUnpinAll = false },
        )
        // 019 FR-005 删除确认：仅自己删除；私聊里全部是自己可撤回的消息时可勾“同时为对方删除”（= 撤回）。
        val deleteTargets = pendingMessageDelete.orEmpty().mapNotNull { id -> uiState.messages.firstOrNull { it.id == id } }
        val peerOption =
            summary.roomType == ChatRoomType.Direct && !summary.peerDeleted && deleteTargets.isNotEmpty() &&
                deleteTargets.all { V4MessageSelection.canRecall(it, currentUserIdForUi, summary.roomType, canRecallOthers = false) }
        V4Alert(
            visible = pendingMessageDelete != null,
            title =
                if (deleteTargets.size > 1) {
                    appPlural(R.plurals.v4_t052_pl_delete_messages_title, deleteTargets.size, deleteTargets.size)
                } else {
                    appString(R.string.v4_019c_delete_message_title)
                },
            text = if (peerOption && deleteForPeer) appString(R.string.v4_019c_recall_body) else appString(R.string.v4_019c_delete_message_body),
            confirmLabel = appString(R.string.delete),
            danger = true,
            confirmTestTag = "v4-message-delete-confirm",
            option =
                if (peerOption) {
                    com.redcode.im.androidapp.ui.v4.V4AlertOption(
                        label = appString(R.string.v4_019c_delete_for_peer, summary.title),
                        checked = deleteForPeer,
                        onCheckedChange = { deleteForPeer = it },
                        testTag = "v4-message-delete-for-peer",
                    )
                } else {
                    null
                },
            onConfirm = {
                val ids = deleteTargets.map { it.id }
                val forPeer = peerOption && deleteForPeer
                selection = null
                if (forPeer) {
                    viewModel.recallMessages(ids) { recalled, failed ->
                        chatInfoToast =
                            when {
                                failed == 0 -> if (ids.size > 1) AppText.plural(R.plurals.v4_t052_pl_recalled_count, recalled, recalled) else null
                                else -> AppText.plural(R.plurals.v4_t052_pl_recall_partial, failed, failed)
                            }
                    }
                } else {
                    viewModel.hideMessages(ids) { deleted, failed ->
                        chatInfoToast =
                            when {
                                failed == 0 -> if (ids.size > 1) AppText.plural(R.plurals.v4_t052_pl_deleted_count, deleted, deleted) else null
                                else -> AppText.plural(R.plurals.v4_t052_pl_delete_partial, failed, failed)
                            }
                    }
                }
            },
            onDismiss = { pendingMessageDelete = null },
        )
        // 撤回确认：自己的消息“撤回后所有人都看不到”；群主 / 管理员撤回他人消息沿用“显示为管理员撤回”的说明。
        val recallTargets = pendingRecall.orEmpty().mapNotNull { id -> uiState.messages.firstOrNull { it.id == id } }
        val recallsOthers = recallTargets.any { it.senderId != currentUserIdForUi }
        V4Alert(
            visible = pendingRecall != null,
            title =
                when {
                    recallTargets.size > 1 -> appPlural(R.plurals.v4_t052_pl_recall_messages_title, recallTargets.size, recallTargets.size)
                    recallsOthers -> appString(R.string.recall_message_title)
                    else -> appString(R.string.v4_019c_recall_title)
                },
            text = if (recallsOthers) appString(R.string.recall_message_body) else appString(R.string.v4_019c_recall_body),
            confirmLabel = appString(R.string.v4_019c_recall),
            danger = true,
            confirmTestTag = "recall-message-confirm-${pendingRecall?.singleOrNull().orEmpty()}",
            onConfirm = {
                val ids = recallTargets.map { it.id }
                selection = null
                viewModel.recallMessages(ids) { recalled, failed ->
                    chatInfoToast =
                        when {
                            failed == 0 -> if (ids.size > 1) AppText.plural(R.plurals.v4_t052_pl_recalled_count, recalled, recalled) else null
                            else -> AppText.plural(R.plurals.v4_t052_pl_recall_partial, failed, failed)
                        }
                }
            },
            onDismiss = { pendingRecall = null },
        )
        V4Alert(
            visible = confirmInterruptedRetryId != null,
            title = appString(R.string.message_interrupted),
            text = appString(R.string.message_interrupted_warning),
            confirmLabel = appString(R.string.message_send_again),
            danger = true,
            onConfirm = { confirmInterruptedRetryId?.let(viewModel::resendMessage) },
            onDismiss = { confirmInterruptedRetryId = null },
        )
        // 转发页（原型 `forwardView`）：整页浮层；多条按时间顺序逐条转发，附言仅明文模式。
        forwardMessages?.let { messages ->
            val messageIds = remember(messages) { messages.map { it.id } }
            val forwardViewModel = rememberOwnedViewModel(messageIds) { viewModel.createForwardViewModel(messages) }
            V4ForwardPage(
                viewModel = forwardViewModel,
                accessToken = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                onlineUserIds = onlineUserIds,
                onCancel = { forwardMessages = null },
                onCompleted = { count ->
                    forwardMessages = null
                    selection = null
                    chatInfoToast = AppText.plural(R.plurals.v4_t052_pl_forward_done, count, count)
                },
                modifier =
                    Modifier
                        .matchParentSize()
                        .clickable(remember { MutableInteractionSource() }, indication = null) {},
            )
        }
        // 已读详情（原型 `readsView`）：群聊已读 / 未读分段，私聊已读时间。
        readsMessage?.let { message ->
            V4ReadsPage(
                message = message,
                roomType = summary.roomType,
                peerId = summary.friendUserId,
                peerName = friendAwareSenderName(summary.friendUserId, summary.title, friendRemarks),
                loadReaders = { viewModel.loadMessageReadList(message.id) },
                loadMembers = viewModel::loadMembersForReads,
                accessToken = accessToken,
                avatarCacheRepository = avatarCacheRepository,
                onBack = { readsMessage = null },
                modifier =
                    Modifier
                        .matchParentSize()
                        .clickable(remember { MutableInteractionSource() }, indication = null) {},
            ) {
                previewBubble(message)
            }
        }
        V4ChatToast(
            message = uiState.errorMessage?.let { message ->
                val networkError = uiState.networkError
                val messageRes = uiState.errorMessageRes
                when (networkError?.kind) {
                    com.redcode.im.androidapp.network.NetworkErrorKind.Connection -> appString(R.string.network_unstable)
                    com.redcode.im.androidapp.network.NetworkErrorKind.Timeout -> appString(R.string.network_request_timeout)
                    com.redcode.im.androidapp.network.NetworkErrorKind.ServiceUnavailable -> appString(R.string.service_unavailable)
                    null -> if (messageRes != null) appString(messageRes) else message
                }
            },
            onDismiss = viewModel::clearError,
        )
        V4ChatToast(
            message = chatInfoToast,
            onDismiss = { chatInfoToast = null },
            durationMillis = 1800L,
            testTag = "chat-info-toast",
        )
        V4Alert(
            visible = showClearHistoryDialog,
            title = appString(R.string.clear_chat_history),
            text = appString(R.string.clear_chat_history_warning),
            confirmLabel = appString(R.string.clear),
            danger = true,
            confirmTestTag = "clear-history-confirm",
            onConfirm = {
                if (!uiState.isClearingHistory) viewModel.clearHistory()
            },
            onDismiss = { showClearHistoryDialog = false },
        )
        V4Alert(
            visible = confirmDeletePeerRemovedChat,
            title = appString(R.string.v4_chat_delete_title),
            text = appString(R.string.v4_019c_delete_chat_text, friendAwareSenderName(summary.friendUserId, summary.title, FriendRemarks.current)),
            confirmLabel = appString(R.string.v4_chat_delete),
            danger = true,
            confirmTestTag = "peer-removed-delete-confirm",
            onConfirm = {
                confirmDeletePeerRemovedChat = false
                onDeleteChat()
            },
            onDismiss = { confirmDeletePeerRemovedChat = false },
        )
    }
    TextEntityActionSheetHost(textEntityHost)
    uiState.messages.firstOrNull { it.id == translatePickerMessageId }?.let { translateMessage ->
        TranslationPairDialog(
            message = translateMessage,
            onConfirm = { source, target ->
                translatePickerMessageId = null
                viewModel.translateMessage(translateMessage, source, target)
            },
            onDismiss = { translatePickerMessageId = null },
        )
    }
    if (uiState.translation.pendingDisclosure != null) {
        TranslationDisclosureDialog(
            onConfirm = viewModel::confirmTranslationDisclosure,
            onDismiss = viewModel::dismissTranslationDisclosure,
        )
    }
    mediaPreview?.let { preview ->
        MediaPreviewOverlay(
            request = preview,
            uiState = uiState,
            viewModel = viewModel,
            onClose = { mediaPreview = null },
            onForward = { message ->
                mediaPreview = null
                if (V4MessageSelection.canForward(message)) forwardMessages = listOf(message)
            },
            onLocate = { message ->
                mediaPreview = null
                viewModel.jumpToMessage(message.id)
            },
            onDelete = { message ->
                mediaPreview = null
                viewModel.hideMessages(listOf(message.id))
            },
        )
    }
}

/** 时间线滚动到某条消息的请求（[nonce] 递增，重复跳同一条也生效）。 */
private data class TimelineJumpRequest(
    val messageId: String,
    val nonce: Long,
)

private data class MessageTimelineEntry(
    val key: String,
    val dayLabel: String? = null,
    val message: ChatMessage? = null,
)

private fun buildMessageTimeline(
    messages: List<ChatMessage>,
    dayLabel: (LocalDate) -> String,
): List<MessageTimelineEntry> {
    val zone = ZoneId.systemDefault()
    var previousDay: LocalDate? = null
    val entries = mutableListOf<MessageTimelineEntry>()
    messages.forEach { message ->
        val day = message.createdAt.atZone(zone).toLocalDate()
        if (day != previousDay) {
            entries += MessageTimelineEntry(key = "day-${message.id}", dayLabel = dayLabel(day))
            previousDay = day
        }
        entries += MessageTimelineEntry(key = message.id, message = message)
    }
    return entries
}

/** 倒排时间线里一项在视口中的对齐位置：0 = 顶边对齐视口顶部，0.5 = 居中。 */
private const val TIMELINE_ALIGN_TOP = 0f
private const val TIMELINE_ALIGN_CENTER = 0.5f

/**
 * 倒排列表（第 0 项贴底）里 `scrollToItem(index, scrollOffset)` 的偏移：`0` 是该项贴在视口底部，负数把它往上抬。
 * [availableHeight] 为去掉上下内边距后的视口高度。比视口高的项按同一公式得到正数：顶部对齐时露出它的顶边。
 */
internal fun timelineItemScrollOffset(
    itemSize: Int,
    availableHeight: Int,
    align: Float,
): Int = -((availableHeight - itemSize) * (1f - align)).roundToInt()

private fun LazyListState.timelineAvailableHeight(): Int {
    val layout = layoutInfo
    return layout.viewportEndOffset - layout.afterContentPadding
}

/**
 * 把第 [index] 项无动画放到视口的指定位置：先让它进入视口完成测量，再按实测高度对齐。
 * 行刚进入组合时测得的高度可能和稳定后不同（模拟器实测首次偏大十几 dp），所以对齐后复查，不准就再对一次。
 * 离最新 / 最早一端太近、抬不到目标位置时自然停在能到的地方。
 */
private suspend fun LazyListState.scrollToTimelineItem(index: Int, align: Float) {
    if (layoutInfo.visibleItemsInfo.none { it.index == index }) scrollToItem(index)
    repeat(3) {
        val item = layoutInfo.visibleItemsInfo.firstOrNull { it.index == index } ?: return
        val target = timelineItemScrollOffset(item.size, timelineAvailableHeight(), align)
        if (item.offset == -target) return
        scrollToItem(index, target)
    }
}

/** 同 [scrollToTimelineItem]，带动画：目标还没进视口时先按估计位置滚过去，再按实测高度校正。 */
private suspend fun LazyListState.animateScrollToTimelineItem(index: Int, align: Float) {
    if (layoutInfo.visibleItemsInfo.none { it.index == index }) {
        animateScrollToItem(index, timelineItemScrollOffset(0, timelineAvailableHeight(), align))
    }
    val item = layoutInfo.visibleItemsInfo.firstOrNull { it.index == index } ?: return
    animateScrollToItem(index, timelineItemScrollOffset(item.size, timelineAvailableHeight(), align))
}

/**
 * 程序滚动被用户手势或另一次滚动打断时会抛 `CancellationException`：只吞掉“被打断”，
 * 让所在的收集循环继续跑；协程本身被取消时照常抛出。
 */
private suspend inline fun keepEffectOnScrollInterrupt(block: () -> Unit) {
    try {
        block()
    } catch (interrupted: kotlinx.coroutines.CancellationException) {
        kotlinx.coroutines.currentCoroutineContext()[Job]?.ensureActive()
    }
}

@Composable
private fun MessageTimeline(
    messages: List<ChatMessage>,
    currentUserId: String,
    summary: ChatSummary,
    messageFontSize: androidx.compose.ui.unit.TextUnit,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onOpenMessageActions: (String) -> Unit,
    onOpenMessageReads: (ChatMessage) -> Unit,
    senderContactFor: ((String) -> GroupMemberTapAction?)?,
    onOpenSenderContact: (GroupMemberTapAction) -> Unit,
    listState: LazyListState,
    jumpToMessageRequest: TimelineJumpRequest?,
    highlightedMessageId: String?,
    composerPanel: String?,
    onPreviewMedia: (List<MediaPreviewItem>, Int) -> Unit,
    onInitialBottomPositioned: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    accessToken: String = "",
    avatarCacheRepository: AvatarCacheRepository? = null,
    selection: V4MessageSelection? = null,
    onToggleSelect: (ChatMessage) -> Unit = {},
    searchQuery: String? = null,
    searchCurrentId: String? = null,
    onOpenAnnouncement: (() -> Unit)? = null,
    greetingEnabled: Boolean = false,
) {
    var renderedMessages by remember(summary.roomId) { mutableStateOf(emptyList<ChatMessage>()) }
    // 015 FR-020 未读分隔条（“以下为新消息”）与打开落点：按本次打开时的服务端水位定位第一条未读，
    // 本次打开期间固定，之后的新消息不移动它。取不到水位时按未读数倒数（v4FirstUnreadAnchor 内回退）。
    val initialReadPosition = uiState.initialReadPosition
    var unreadAnchorId by remember(summary.roomId) { mutableStateOf<String?>(null) }
    var unreadAnchorResolved by remember(summary.roomId) { mutableStateOf(false) }
    var pendingRemoteMessages by remember(summary.roomId) { mutableStateOf<List<ChatMessage>?>(null) }
    var userScrolledTimeline by remember(summary.roomId) { mutableStateOf(false) }
    // 刷新结果写库后时间线要等库重新查询才更新：等远端批次应用完且刷新后的最新一条进入时间线再定位（复核 #1）。
    val latestAfterRefresh = uiState.initialTimelineLatestId
    val renderedHasRefreshedLatest =
        pendingRemoteMessages == null &&
            renderedMessages.isNotEmpty() &&
            (latestAfterRefresh == null || renderedMessages.any { it.id == latestAfterRefresh })
    LaunchedEffect(renderedHasRefreshedLatest, initialReadPosition) {
        if (!unreadAnchorResolved && renderedHasRefreshedLatest && initialReadPosition != null) {
            unreadAnchorId =
                v4FirstUnreadAnchor(
                    renderedMessages,
                    currentUserId,
                    initialReadPosition.unreadCount,
                    initialReadPosition.lastReadAt,
                    initialReadPosition.lastReadMessageId,
                    allowOldestFallback = !initialReadPosition.fromFallback,
                )
            unreadAnchorResolved = true
            RedCodeChatTrace.append(
                "timeline room=${summary.roomId} stage=unread-anchor unread=${initialReadPosition.unreadCount} " +
                    "watermark=${initialReadPosition.lastReadAt != null} lastReadAt=${initialReadPosition.lastReadAt ?: "-"} " +
                    "mentionId=${initialReadPosition.firstUnreadMentionMessageId ?: "-"} " +
                    "fallback=${initialReadPosition.fromFallback} hasError=${uiState.initialMessagesError != null} " +
                    "userScrolledTimeline=$userScrolledTimeline anchor=${unreadAnchorId ?: "-"}",
            )
        }
    }
    val pollsAvailable = viewModel.pollRepository != null
    val groupings =
        remember(renderedMessages, unreadAnchorId, pollsAvailable) {
            v4MessageGroupings(renderedMessages, pollsAvailable = pollsAvailable, breakBefore = unreadAnchorId)
        }
    var lastScrolledHighlightId by remember(summary.roomId) { mutableStateOf<String?>(null) }
    var lastScrolledHighlightRequest by remember(summary.roomId) { mutableStateOf(0L) }
    var appliedTimelineSourceKey by remember(summary.roomId) { mutableStateOf(uiState.timelineSourceKey) }
    var handledScrollToLatestRequest by remember(summary.roomId) { mutableStateOf(uiState.scrollToLatestRequest) }
    var autoScrolledRoomId by remember(summary.roomId) { mutableStateOf<String?>(null) }
    var knownMessageIds by remember(summary.roomId) { mutableStateOf(emptySet<String>()) }
    var knownLatestAt by remember(summary.roomId) { mutableStateOf<Instant?>(null) }
    var freshMessageIds by remember(summary.roomId) { mutableStateOf(emptySet<String>()) }
    var forceScrollToBottom by remember(summary.roomId) { mutableStateOf(false) }
    var awaitingLocalMessageConfirmation by remember(summary.roomId) { mutableStateOf(false) }
    // 打开时有未读：等首屏刷新给出阅读位置、落在第一条未读后再显示；否则本机缓存直接显示在底部。
    // 在本机消息到达、要决定是否先显示的那一刻判断（见首屏 effect），实时摘要那时通常已从本机库读出。
    // 缓存先显示之后，刷新回来还要补一次落点（会话列表的未读数可能滞后，例如从通知点进来）。
    var refreshLandingPending by remember(summary.roomId) { mutableStateOf(false) }
    // 换列表快照那一刻是否在底部附近：新消息插在第 0 项之前，列表按 key 保持原位，要靠它决定是否跟到最新。
    var nearBottomAtApply by remember(summary.roomId) { mutableStateOf(true) }
    var followRequest by remember(summary.roomId) { mutableLongStateOf(0L) }
    var lastRemoteApplyAtMs by remember(summary.roomId) { mutableLongStateOf(0L) }
    val appLanguage = LocalAppLanguage.current
    val today = LocalDate.now(ZoneId.systemDefault())
    val todayLabel = appString(R.string.today)
    val yesterdayLabel = appString(R.string.yesterday)
    val dayBeforeYesterdayLabel = appString(R.string.day_before_yesterday)
    val entries = remember(renderedMessages, appLanguage, today, todayLabel, yesterdayLabel, dayBeforeYesterdayLabel) {
        buildMessageTimeline(renderedMessages) { day ->
            messageDayLabel(
                day, today, Locale.forLanguageTag(appLanguage.languageTag),
                todayLabel, yesterdayLabel, dayBeforeYesterdayLabel,
            )
        }
    }
    // 倒排时间线：列表第 0 项是最新一条，贴在视口底部（`reverseLayout`）。进会话不用滚动就在最新一条；
    // 键盘弹出、输入栏变高时内容跟着底边走；更早的历史接在列表末尾（屏幕上方），不带动画面。
    val timelineItems = remember(entries) { entries.asReversed() }
    val currentMessages by rememberUpdatedState(messages)
    val currentItems by rememberUpdatedState(timelineItems)
    val currentReadPosition by rememberUpdatedState(initialReadPosition)
    val currentOnInitialBottomPositioned by rememberUpdatedState(onInitialBottomPositioned)

    fun applyRenderedMessages(next: List<ChatMessage>) {
        nearBottomAtApply = isNearReversedTimelineBottom(listState.firstVisibleItemIndex)
        renderedMessages = next
        pendingRemoteMessages = null
    }

    LaunchedEffect(messages, autoScrolledRoomId, uiState.timelineSourceKey) {
        if (appliedTimelineSourceKey != uiState.timelineSourceKey) {
            // 进入/离开定位上下文窗口或窗口翻页：立即替换列表快照，并把当前消息视为已知，
            // 避免整段替换被当成“新消息”触发入场动画或跟随到底部。
            appliedTimelineSourceKey = uiState.timelineSourceKey
            renderedMessages = messages
            pendingRemoteMessages = null
            knownMessageIds = messages.mapTo(mutableSetOf()) { it.id }
            knownLatestAt = messages.lastOrNull()?.createdAt
            freshMessageIds = emptySet()
            return@LaunchedEffect
        }
        val renderedIds = renderedMessages.mapTo(mutableSetOf()) { it.id }
        val renderedById = renderedMessages.associateBy { it.id }
        val hasLocalMessageMutation =
            (messages.filter { it.id.startsWith("local-") } + renderedMessages.filter { it.id.startsWith("local-") })
                .distinctBy { it.id }
                .any { message -> renderedById[message.id] != message || messages.none { it.id == message.id } }
        val hasAttachmentCacheMutation =
            messages.any { message ->
                val rendered = renderedById[message.id] ?: return@any false
                message.parts != rendered.parts &&
                    message.parts.any { part ->
                        val current = part.attachment ?: return@any false
                        val previous = rendered.parts.firstOrNull { it.position == part.position }?.attachment
                        current.localPath != previous?.localPath || current.thumbnailLocalPath != previous?.thumbnailLocalPath
                    }
            }
        val hasRemoteTimelineMutation = messages != renderedMessages
        val hasNewLocalPending =
            messages.any { message ->
                message.id.startsWith("local-") &&
                    message.status == MessageStatus.Pending &&
                    message.id !in renderedIds
            }
        if (hasNewLocalPending) {
            awaitingLocalMessageConfirmation = true
        }
        val isInitialPositioning = autoScrolledRoomId != summary.roomId
        val isTimelineCleared = messages.isEmpty() && renderedMessages.isNotEmpty()
        val hasLocalTimelineMutation =
            hasNewLocalPending ||
                awaitingLocalMessageConfirmation ||
                hasLocalMessageMutation ||
                hasAttachmentCacheMutation
        val applyImmediately =
            shouldRefreshRenderedTimeline(
                renderedTimelineIsEmpty = renderedMessages.isEmpty(),
                hasLocalTimelineMutation =
                    hasLocalTimelineMutation ||
                        isInitialPositioning && hasRemoteTimelineMutation ||
                        isTimelineCleared,
                hasRemoteTimelineMutation = false,
            )
        if (applyImmediately) {
            applyRenderedMessages(messages)
        } else if (
            shouldBatchRemoteTimelineMutation(
                isInitialPositioning = isInitialPositioning,
                hasLocalTimelineMutation = hasLocalTimelineMutation,
                hasRemoteTimelineMutation = hasRemoteTimelineMutation,
            )
        ) {
            // 远端变化交给下面的收集器：第一条立即进列表，连续到达的按最小间隔合并，避免刷屏时逐条重排。
            pendingRemoteMessages = messages
        }
        if (
            awaitingLocalMessageConfirmation &&
                messages.none { it.id.startsWith("local-") && it.status == MessageStatus.Pending }
        ) {
            awaitingLocalMessageConfirmation = false
        }
    }
    val userTimelineScrollConnection =
        remember(summary.roomId) {
            object : NestedScrollConnection {
                override fun onPreScroll(available: Offset, source: NestedScrollSource): Offset {
                    if (source == NestedScrollSource.UserInput && available.y != 0f && (!userScrolledTimeline || pendingRemoteMessages != null)) {
                        userScrolledTimeline = true
                        // 手势开始时把当前消息视为已知，避免本次手势结束后重复处理旧增量。
                        knownMessageIds = currentMessages.mapTo(mutableSetOf()) { it.id }
                        knownLatestAt = currentMessages.lastOrNull()?.createdAt
                        freshMessageIds = emptySet()
                        renderedMessages = currentMessages
                        pendingRemoteMessages = null
                    }
                    return Offset.Zero
                }
            }
        }

    /** 落在最早一条未读 @（居中并高亮）或第一条未读（分隔条置顶）；都不在已加载范围时返回 false。 */
    // animated：列表已经显示（缓存先显示、刷新后校正落点）时平滑滚过去，不瞬间跳；用户伸手打断就让出，不反复抢位置。
    suspend fun landOnUnread(animated: Boolean = false): Boolean {
        suspend fun place(index: Int, align: Float) {
            if (animated) {
                keepEffectOnScrollInterrupt { listState.animateScrollToTimelineItem(index, align) }
            } else {
                listState.scrollToTimelineItem(index, align)
            }
        }
        val readPos = currentReadPosition
        val hasUnread = readPos == null || readPos.unreadCount > 0
        if (!hasUnread) return false
        val anchorId = unreadAnchorId
        // 024 FR-007：优先落在最早一条未读 @；那条已不可用（被删 / 隐藏 / 超出已加载范围）时回落到第一条未读。
        val mentionId = readPos?.firstUnreadMentionMessageId
        val landing =
            com.redcode.im.androidapp.data.chat.chooseOpenLanding(mentionId, anchorId, hasUnread = hasUnread) { id -> currentItems.any { it.key == id } }
        val landingTargets =
            listOfNotNull(
                (landing as? com.redcode.im.androidapp.data.chat.ChatOpenLanding.Mention)?.messageId,
                anchorId,
            ).distinct()
        for (targetId in landingTargets) {
            val anchored =
                withTimeoutOrNull(2_500L) {
                    var visible: Boolean
                    do {
                        withFrameNanos { }
                        val items = currentItems
                        val index = items.indexOfFirst { it.key == targetId }
                        if (index < 0) return@withTimeoutOrNull false
                        if (targetId == mentionId) {
                            place(index, TIMELINE_ALIGN_CENTER)
                        } else {
                            // 当天第一条未读上面是日期胶囊（倒排里是它的下一项）：一起露出。
                            val target = if (index + 1 < items.size && items[index + 1].key == "day-$targetId") index + 1 else index
                            place(target, TIMELINE_ALIGN_TOP)
                        }
                        withFrameNanos { }
                        visible = listState.layoutInfo.visibleItemsInfo.any { it.key == targetId }
                        if (visible) {
                            // 过一帧后行高已稳定，再对齐一次。
                            val settled = currentItems.indexOfFirst { it.key == targetId }
                            if (settled == index) {
                                if (targetId == mentionId) {
                                    place(index, TIMELINE_ALIGN_CENTER)
                                } else {
                                    val target = if (index + 1 < items.size && items[index + 1].key == "day-$targetId") index + 1 else index
                                    place(target, TIMELINE_ALIGN_TOP)
                                }
                            }
                        }
                    } while (!visible && !animated)
                    visible
                } == true
            RedCodeChatTrace.append(
                "timeline room=${summary.roomId} stage=initial-unread-anchor anchored=$anchored " +
                    "mention=${targetId == mentionId} first=${listState.firstVisibleItemIndex} total=${listState.layoutInfo.totalItemsCount}",
            )
            if (anchored) {
                if (targetId == mentionId) viewModel.highlightMessage(targetId)
                return true
            }
        }
        return false
    }

    LaunchedEffect(
        summary.roomId,
        highlightedMessageId,
        uiState.isInitialMessagesLoading,
        uiState.initialMessagesError,
    ) {
        if (autoScrolledRoomId == summary.roomId) return@LaunchedEffect
        if (highlightedMessageId != null) {
            // 高亮入口不落在底部，由高亮定位负责滚动；首屏门禁在这里放开。
            autoScrolledRoomId = summary.roomId
            currentOnInitialBottomPositioned(true)
            return@LaunchedEffect
        }
        if (uiState.isInitialMessagesLoading) {
            // 没有未读：本机缓存一到就显示，不等网络。倒排列表的初始位置就是最新一条，不需要定位。
            // 有未读：等刷新给出阅读位置再落点（刷新结束时本 effect 会重启走下面的分支）；网络慢到超时还没回来，
            // 先按本机未读数落在大致位置显示缓存，刷新回来后再校正。
            snapshotFlow { currentItems.isNotEmpty() }.first { it }
            val live = viewModel.liveSummary.value
            val early = shouldRevealCachedTimelineEarly(openedWithUnread = hasUnreadAtOpen(summary, live))
            if (!early) {
                delay(UNREAD_LANDING_MAX_WAIT_MS)
                val localUnread = maxOf(summary.unreadCount, viewModel.liveSummary.value?.unreadCount ?: 0)
                val localAnchor = v4FirstUnreadAnchor(renderedMessages, currentUserId, localUnread, null, null)
                val index = currentItems.indexOfFirst { it.key == localAnchor }
                if (index >= 0) {
                    withFrameNanos { }
                    listState.scrollToTimelineItem(index, TIMELINE_ALIGN_TOP)
                }
            }
            refreshLandingPending = true
            autoScrolledRoomId = summary.roomId
            currentOnInitialBottomPositioned(true)
            RedCodeChatTrace.append("timeline room=${summary.roomId} stage=initial-cached entries=${currentItems.size}")
            return@LaunchedEffect
        }
        // 刷新已结束（成功或失败）。失败且本机有缓存时照样显示缓存，按本机未读数落点。
        snapshotFlow { currentItems.isNotEmpty() }.first { it }
        // 015 FR-020：有未读时落在第一条未读（分隔条置于视口顶部），否则落在底部。
        // 阅读位置与首屏消息同一次状态更新到达，这里最多等 1s，超时按底部处理。
        withTimeoutOrNull(1_000L) { snapshotFlow { unreadAnchorResolved }.first { it } }
        val landed = landOnUnread()
        if (!landed) {
            // 等待期间列表快照可能换过（按 key 保持的位置不一定还在最新一条）：回到第 0 项。
            withFrameNanos { }
            keepEffectOnScrollInterrupt { listState.scrollToItem(0) }
        }
        RedCodeChatTrace.append(
            "timeline room=${summary.roomId} stage=initial-aligned unread=$landed entries=${currentItems.size} " +
                "total=${listState.layoutInfo.totalItemsCount} first=${listState.firstVisibleItemIndex}",
        )
        autoScrolledRoomId = summary.roomId
        currentOnInitialBottomPositioned(true)
    }
    LaunchedEffect(summary.roomId, uiState.isInitialMessagesLoading) {
        if (!refreshLandingPending || uiState.isInitialMessagesLoading) return@LaunchedEffect
        if (uiState.initialMessagesError != null) {
            // 刷新失败时先不丢掉 refreshLandingPending，等连接恢复自动重试成功后再补执行落点校正；
            // 若用户已经接管滚动则直接结束等待。
            if (userScrolledTimeline) refreshLandingPending = false
            return@LaunchedEffect
        }
        // 缓存已先显示，刷新带回了阅读位置：会话列表的未读数滞后时（例如从通知点进来）这里才知道有未读，
        // 先等远端批次应用完成且未读锚点解析完成，再在不打断用户滚动的前提下完成落点校正，完成后才清零标记。
        val ready =
            withTimeoutOrNull(1_500L) {
                snapshotFlow { pendingRemoteMessages == null && unreadAnchorResolved }.first { it }
            } != null
        if (!ready) {
            RedCodeChatTrace.append(
                "timeline room=${summary.roomId} stage=refresh-landing-timeout pending=${pendingRemoteMessages != null} " +
                    "anchorResolved=$unreadAnchorResolved userScrolled=$userScrolledTimeline",
            )
        }
        if (userScrolledTimeline) {
            refreshLandingPending = false
            return@LaunchedEffect
        }
        val landed = if (unreadAnchorResolved) landOnUnread(animated = true) else false
        val confirmedNoUnread = currentReadPosition != null && currentReadPosition!!.unreadCount <= 0
        if (!landed && (unreadAnchorResolved || confirmedNoUnread) && !userScrolledTimeline) {
            withFrameNanos { }
            if (listState.firstVisibleItemIndex > 0 || listState.firstVisibleItemScrollOffset > 0) {
                keepEffectOnScrollInterrupt { listState.animateScrollToItem(0) }
            }
        }
        refreshLandingPending = false
        RedCodeChatTrace.append(
            "timeline room=${summary.roomId} stage=refresh-landing unread=$landed ready=$ready " +
                "entries=${currentItems.size} first=${listState.firstVisibleItemIndex}",
        )
    }
    LaunchedEffect(highlightedMessageId, uiState.highlightRequest, timelineItems) {
        val messageId = highlightedMessageId ?: return@LaunchedEffect
        val request = uiState.highlightRequest
        // 每次定位请求（highlightRequest 递增）都重新滚动，重复点击同一条置顶也会跳转。
        if (lastScrolledHighlightId != messageId || lastScrolledHighlightRequest != request) {
            val index = timelineItems.indexOfFirst { it.message?.id == messageId }
            if (index >= 0) {
                keepEffectOnScrollInterrupt { listState.animateScrollToTimelineItem(index, TIMELINE_ALIGN_CENTER) }
                lastScrolledHighlightId = messageId
                lastScrolledHighlightRequest = request
            }
        }
    }
    LaunchedEffect(jumpToMessageRequest) {
        val request = jumpToMessageRequest ?: return@LaunchedEffect
        // 015 FR-023：跳到第一条未读，放在视口顶部（不高亮）；找不到（不在已渲染范围）时退回底部。
        val index = currentItems.indexOfFirst { it.key == request.messageId }
        keepEffectOnScrollInterrupt {
            if (index < 0) {
                listState.animateScrollToItem(0)
            } else {
                listState.animateScrollToTimelineItem(index, TIMELINE_ALIGN_TOP)
            }
        }
    }
    LaunchedEffect(uiState.scrollToLatestRequest) {
        val request = uiState.scrollToLatestRequest
        if (request == handledScrollToLatestRequest) return@LaunchedEffect
        handledScrollToLatestRequest = request
        // 等列表快照换回最新消息后再回到最新一条。
        withTimeoutOrNull(1_500L) {
            snapshotFlow { currentItems.firstOrNull { it.message != null }?.message?.id }
                .first { it == currentMessages.lastOrNull()?.id }
        }
        withFrameNanos { }
        keepEffectOnScrollInterrupt { listState.scrollToItem(0) }
    }
    LaunchedEffect(listState, uiState.isViewingMessageContext, uiState.hasNewerContextMessages) {
        if (!uiState.isViewingMessageContext || !uiState.hasNewerContextMessages) return@LaunchedEffect
        // 上下文窗口接近底部（倒排里是靠近第 0 项）时向后翻页；与缓存重叠后窗口并入最新消息，不再翻页。
        snapshotFlow { listState.firstVisibleItemIndex to listState.layoutInfo.totalItemsCount }
            .collect { (firstVisible, total) ->
                if (total > 0 && firstVisible <= 2) viewModel.loadNewerContextMessages()
            }
    }
    LaunchedEffect(entries) {
        val ids = entries.mapNotNull { it.message?.id }.toSet()
        val latest = entries.lastOrNull { it.message != null }?.message
        val hasNewerLatest =
            latest != null && (knownLatestAt == null || latest.createdAt > knownLatestAt!!)
        val newIds = if (knownMessageIds.isNotEmpty() && hasNewerLatest) ids - knownMessageIds else emptySet()
        val selfPendingIds =
            entries
                .mapNotNull { it.message }
                .filter { it.senderId == currentUserId && it.id.startsWith("local-") }
                .map { it.id }
                .toSet()
        val newlyAddedSelfPending = if (knownMessageIds.isEmpty()) emptySet() else selfPendingIds - knownMessageIds
        // 首屏落点完成前（例如本机缓存过期、首屏刷新带回一批新消息）位置由落点逻辑决定：不播入场动画、不跟随到底部。
        val initialPositioned = autoScrolledRoomId == summary.roomId
        val animatedIds =
            if (!shouldTreatAsLiveArrival(initialPositioned = initialPositioned, refreshLandingPending = refreshLandingPending)) emptySet() else messageEntryAnimationIds(
                newIds = newIds,
                removedIds = knownMessageIds - ids,
                selfSentIds = entries.mapNotNullTo(mutableSetOf()) { entry -> entry.message?.takeIf { it.senderId == currentUserId }?.id },
            )
        if (animatedIds.isNotEmpty()) {
            freshMessageIds = freshMessageIds + animatedIds
        }
        if (newlyAddedSelfPending.isNotEmpty()) {
            freshMessageIds = freshMessageIds + newlyAddedSelfPending
            forceScrollToBottom = true
        }
        knownMessageIds = ids
        knownLatestAt = latest?.createdAt
        // 本人刚发出的一定跟到底部；对方的新消息只在原来就在底部附近时跟随（刷新落点未完成时交给落点处理）。
        val followRemote =
            newIds.isNotEmpty() &&
                shouldTreatAsLiveArrival(initialPositioned = initialPositioned, refreshLandingPending = refreshLandingPending) &&
                shouldFollowRemoteMessages(forceScrollToBottom = false, nearBottom = nearBottomAtApply)
        if (newlyAddedSelfPending.isNotEmpty() || followRemote) followRequest += 1
    }
    LaunchedEffect(
        listState,
        uiState.isLoadingOlder,
        uiState.hasOlderMessages,
        autoScrolledRoomId,
    ) {
        if (autoScrolledRoomId != summary.roomId || uiState.isLoadingOlder || !uiState.hasOlderMessages) {
            return@LaunchedEffect
        }
        RedCodeChatTrace.append(
            "timeline room=${summary.roomId} stage=older-ready total=${listState.layoutInfo.totalItemsCount} " +
                "lastVisible=${listState.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: -1}",
        )
        // 往更早的方向滚、离已加载的最早一条还差几项时就开始加载下一页，滚动不用停在顶部等。
        // 更早的消息接在列表末尾，列表按 key 保持当前位置，加载完不需要再把画面滚回原处。
        snapshotFlow {
            val layout = listState.layoutInfo
            Triple(
                layout.totalItemsCount,
                layout.visibleItemsInfo.lastOrNull()?.index ?: -1,
                listState.isScrollInProgress && listState.lastScrolledForward,
            )
        }.collect { (total, lastVisible, scrollingTowardOlder) ->
            if (shouldLoadOlderHistory(total, lastVisible, scrollingTowardOlder)) {
                RedCodeChatTrace.append("timeline room=${summary.roomId} stage=older-prefetch total=$total lastVisible=$lastVisible")
                viewModel.loadOlderMessages()
            }
        }
    }
    LaunchedEffect(summary.roomId, autoScrolledRoomId) {
        if (autoScrolledRoomId != summary.roomId) return@LaunchedEffect
        snapshotFlow { pendingRemoteMessages }
            .filterNotNull()
            .conflate()
            .collect { _ ->
                // 平时一条消息立即进列表；连续到达时两次换快照至少间隔 REMOTE_TIMELINE_MIN_APPLY_INTERVAL_MS，期间的变化合并成一次。
                val wait = remoteTimelineApplyDelayMs(android.os.SystemClock.uptimeMillis(), lastRemoteApplyAtMs)
                if (wait > 0) delay(wait)
                val latest = pendingRemoteMessages ?: return@collect
                applyRenderedMessages(latest)
                lastRemoteApplyAtMs = android.os.SystemClock.uptimeMillis()
                RedCodeChatTrace.append(
                    "timeline room=${summary.roomId} stage=remote-batch entries=${latest.size} " +
                        "total=${listState.layoutInfo.totalItemsCount} first=${listState.firstVisibleItemIndex} " +
                        "scrolling=${listState.isScrollInProgress}",
                )
            }
    }
    LaunchedEffect(summary.roomId, autoScrolledRoomId) {
        if (autoScrolledRoomId != summary.roomId) return@LaunchedEffect
        // 只处理落点完成之后的新请求：snapshotFlow 启动时会先发出当前值，那是落点之前积下的，不能再执行。
        val requestAtStart = followRequest
        snapshotFlow { followRequest }
            .conflate()
            .collect { request ->
                if (request <= requestAtStart) return@collect
                // 等新行进入列表并完成布局：此时列表按 key 停在原位，新消息在底边之外，滚到第 0 项把它们带进来。
                withFrameNanos { }
                val ids = freshMessageIds
                val force = forceScrollToBottom
                if (listState.layoutInfo.totalItemsCount == 0) return@collect
                // 对方的消息不抢手势：用户正在拖动 / 惯性滚动时不跟随。
                if (!force && listState.isScrollInProgress) return@collect
                keepEffectOnScrollInterrupt { listState.animateScrollToItem(0) }
                RedCodeChatTrace.append(
                    "timeline room=${summary.roomId} stage=follow-bottom entries=${currentItems.size} " +
                        "total=${listState.layoutInfo.totalItemsCount} first=${listState.firstVisibleItemIndex} " +
                        "scrolling=${listState.isScrollInProgress}",
                )
                if (ids.isNotEmpty()) {
                    // 只清除本轮已处理的新消息，动画期间到达的消息保留给下一轮合并。
                    freshMessageIds = freshMessageIds - ids
                }
                forceScrollToBottom = false
            }
    }
    LazyColumn(
        modifier = modifier.nestedScroll(userTimelineScrollConnection).testTag("message-timeline"),
        state = listState,
        reverseLayout = true,
        // 原型 `.messages`：左右 10、底部 12；行间距由每行自己决定（同组 2dp、组间 8dp）。
        contentPadding = PaddingValues(start = 10.dp, end = 10.dp, top = 8.dp, bottom = MESSAGE_TIMELINE_BOTTOM_PADDING),
    ) {
        if (entries.none { it.message != null } && !uiState.isLoadingOlder) {
            item(key = "empty") {
                // 原型 `.chat-empty .ce-card.glass`：问候大表情（`ce-greet`，点按发送 👋）+ 文案卡片（011 T052）。
                val colors = V4Theme.colors
                val greeting = remember { com.redcode.im.androidapp.feature.chat.v4.V4EmojiCatalog.bigEmoji(V4_GREETING_EMOJI) }
                // 倒排列表里单独一项会贴底：撑满视口高度，卡片仍在上方。
                Box(Modifier.fillMaxWidth().fillParentMaxHeight().padding(vertical = 40.dp), contentAlignment = Alignment.TopCenter) {
                    Column(
                        modifier =
                            Modifier
                                .width(240.dp)
                                .v4ComposerGlass(colors, RoundedCornerShape(24.dp))
                                .padding(horizontal = 20.dp, vertical = 18.dp)
                                .testTag("chat-empty-card"),
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        if (greetingEnabled && greeting != null) {
                            com.redcode.im.androidapp.feature.chat.v4.V4BigEmojiGlyphs(
                                assets = greeting,
                                animate = V4Theme.appearance.bigEmojiAnimation,
                                isSelf = false,
                                onTap = { viewModel.sendQuickText(V4_GREETING_EMOJI) },
                                modifier = Modifier.testTag("chat-empty-greet"),
                            )
                        }
                        Text(appString(R.string.v4_chat_empty_title), style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text)
                        Text(
                            appString(if (greetingEnabled && greeting != null) R.string.v4_t052_chat_empty_greet_text else R.string.v4_chat_empty_text),
                            style = V4Theme.typography.sm,
                            color = colors.textSecondary,
                            textAlign = TextAlign.Center,
                        )
                    }
                }
            }
        }
        items(timelineItems, key = MessageTimelineEntry::key) { entry ->
            // 一项里有多块内容（分隔条 + 消息）：包一层 Column，顺序不受倒排影响。
            Column(Modifier.fillMaxWidth()) {
                entry.dayLabel?.let { label ->
                    V4TimelinePill(label, textModifier = Modifier.testTag("message-day-label"))
                }
                entry.message?.let { message ->
                    if (message.id == unreadAnchorId) V4UnreadSeparator()
                    ChatMessageRow(
                        message = message,
                        currentUserId = currentUserId,
                        summary = summary,
                        messageFontSize = messageFontSize,
                        uiState = uiState,
                        viewModel = viewModel,
                        onOpenMessageActions = onOpenMessageActions,
                        onOpenMessageReads = onOpenMessageReads,
                        senderContactFor = senderContactFor,
                        onOpenSenderContact = onOpenSenderContact,
                        highlightedMessageId = highlightedMessageId,
                        onPreviewMedia = onPreviewMedia,
                        freshEntry = entry.message.id in freshMessageIds,
                        grouping = groupings[message.id] ?: V4MessageGrouping.Standalone,
                        accessToken = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        selection = selection,
                        onToggleSelect = onToggleSelect,
                        searchQuery = searchQuery,
                        searchCurrent = message.id == searchCurrentId,
                        onOpenAnnouncement = onOpenAnnouncement,
                    )
                }
            }
        }
        if (messages.isNotEmpty() && uiState.hasOlderMessages && uiState.isLoadingOlder) {
            // 倒排列表的末尾 = 屏幕最上方。
            item(key = "load-older") {
                Box(
                    modifier = Modifier.fillMaxWidth().padding(vertical = 4.dp),
                    contentAlignment = Alignment.Center,
                ) {
                    com.redcode.im.androidapp.ui.v4.V4Spinner(Modifier.testTag("load-older-messages"), size = 18.dp)
                }
            }
        }
    }
}

/**
 * 一条消息（v4，原型 `.msg-row`）：系统类消息是居中胶囊；其余是气泡——群聊里对方消息左侧有头像位
 * （一组只有最后一条显示头像），己方消息靠右，发送失败时气泡外侧有重发按钮。
 * 入场动画（[runMessageEntryAnimation]）沿用 v3：断网恢复后补到的消息也要完整播完，不能停在透明。
 */
@Composable
private fun ChatMessageRow(
    message: ChatMessage,
    currentUserId: String,
    summary: ChatSummary,
    messageFontSize: androidx.compose.ui.unit.TextUnit,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onOpenMessageActions: (String) -> Unit,
    onOpenMessageReads: (ChatMessage) -> Unit,
    highlightedMessageId: String?,
    onPreviewMedia: (List<MediaPreviewItem>, Int) -> Unit,
    freshEntry: Boolean = false,
    senderContactFor: ((String) -> GroupMemberTapAction?)? = null,
    onOpenSenderContact: (GroupMemberTapAction) -> Unit = {},
    grouping: V4MessageGrouping = V4MessageGrouping.Standalone,
    accessToken: String = "",
    avatarCacheRepository: AvatarCacheRepository? = null,
    selection: V4MessageSelection? = null,
    onToggleSelect: (ChatMessage) -> Unit = {},
    searchQuery: String? = null,
    searchCurrent: Boolean = false,
    onOpenAnnouncement: (() -> Unit)? = null,
) {
    val colors = V4Theme.colors
    var confirmInterruptedRetry by remember(message.id) { mutableStateOf(false) }
    if (confirmInterruptedRetry) {
        V4ChatConfirm(
            title = appString(R.string.message_interrupted),
            text = appString(R.string.message_interrupted_warning),
            confirmLabel = appString(R.string.message_send_again),
            confirmTestTag = "interrupted-retry-confirm-${message.id}",
            onConfirm = { viewModel.resendMessage(message.id) },
            onDismissed = { confirmInterruptedRetry = false },
        )
    }
    val isSelf = message.senderId == currentUserId
    val isGroup = summary.roomType == ChatRoomType.Group
    val isHighlighted = message.id == highlightedMessageId
    // 新消息从透明开始，避免入场动画前先整条闪现一帧。
    val entryProgress = remember { Animatable(if (freshEntry) 0f else 1f) }
    LaunchedEffect(freshEntry) {
        runMessageEntryAnimation(entryProgress, freshEntry)
    }
    val density = LocalDensity.current
    val entryOffsetPx = with(density) { 28.dp.toPx() }
    val entryModifier =
        Modifier.graphicsLayer {
            translationY = (1f - entryProgress.value) * entryOffsetPx
            alpha = entryProgress.value
        }
    val kind = v4BubbleKind(message, pollsAvailable = viewModel.pollRepository != null)
    when (kind) {
        V4BubbleKind.RecalledByAdmin -> {
            // 群主/管理员撤回：居中的系统胶囊。
            V4TimelinePill(appString(R.string.message_recalled_by_admin), textModifier = Modifier.testTag("recalled-by-admin-${message.id}"))
            return
        }
        V4BubbleKind.Recalled -> {
            V4TimelinePill(appString(R.string.message_deleted), modifier = entryModifier, textModifier = Modifier.testTag("recalled-message-${message.id}"))
            return
        }
        V4BubbleKind.System -> {
            // 群公告“已更新”系统消息：胶囊内追加“查看”，打开该群公告页（删除、未知 action、非群聊不显示）。
            val openAnnouncement = onOpenAnnouncement?.takeIf { showsGroupAnnouncementViewAction(message, summary.roomType) }
            V4TimelinePill(
                message.visibleText(),
                modifier = entryModifier,
                textModifier = Modifier.testTag("system-message-${message.id}"),
                actionText = openAnnouncement?.let { appString(R.string.system_msg_group_announcement_view) },
                onAction = openAnnouncement,
                actionModifier = Modifier.testTag("system-message-announcement-view-${message.id}"),
            )
            return
        }
        else -> Unit
    }
    val palette = v4BubblePalette(colors, isSelf)
    val failed = message.status == MessageStatus.Failed || message.status == MessageStatus.Interrupted
    val footerContent: @Composable (Color) -> Unit = { metaColor ->
        MessageFooter(
            message = message,
            timeText = formatMessageTime(message.createdAt),
            isSelf = isSelf,
            isGroup = isGroup,
            metaColor = metaColor,
            onOpenReads = { onOpenMessageReads(message) },
        )
    }
    val retryButton: @Composable () -> Unit = {
        V4RetryButton(
            onClick = {
                if (message.status == MessageStatus.Interrupted) confirmInterruptedRetry = true else viewModel.resendMessage(message.id)
            },
            modifier =
                Modifier.testTag(
                    if (message.status == MessageStatus.Interrupted) "interrupted-message-${message.id}" else "resend-message-${message.id}",
                ),
        )
    }
    // 多选（原型 `.selecting .msg-row`）：左侧让出 34dp 放选择圈，整行点按切换，气泡内的点击 / 长按不再响应。
    val selecting = selection != null && V4MessageSelection.isSelectable(message)
    Box(
        modifier =
            Modifier
                .fillMaxWidth()
                .padding(top = if (grouping.continuesPrevious) 2.dp else 8.dp)
                .then(entryModifier),
    ) {
    BoxWithConstraints(
        modifier =
            Modifier
                .fillMaxWidth()
                .padding(start = if (selecting) 34.dp else 0.dp),
    ) {
        // 原型 `.bubble { max-width: min(78%, 480px) }`。
        val messageBlockMaxWidth = minOf(maxWidth * 0.78f, 480.dp)
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = if (isSelf) Arrangement.End else Arrangement.Start,
            verticalAlignment = Alignment.Bottom,
        ) {
            // 群聊点发送者头像/名称弹资料卡（受限成员给轻提示）；不可联系时不加点击（保持无反应、无涟漪）。
            val senderContact = if (!isSelf) senderContactFor?.invoke(message.senderId) else null
            val profileAdminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
            val friendRemarks by FriendRemarks.flow.collectAsState()
            val senderDisplayName =
                if (isGroup) {
                    groupSenderDisplayName(message.senderId, message.senderName, uiState.groupMembers, profileAdminOnly, friendRemarks)
                        .withAccountDeletedTag(message.senderAccountDeleted)
                } else {
                    message.senderName
                }
            val senderClickModifier =
                if (senderContact != null) {
                    Modifier.clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                        role = Role.Button,
                    ) { onOpenSenderContact(senderContact) }
                } else {
                    Modifier
                }
            if (isGroup && !isSelf) {
                if (grouping.showAvatar(isGroup, isSelf)) {
                    V4CachedAvatar(
                        kind = CachedAvatarKind.User,
                        entityId = message.senderId,
                        objectKey = uiState.groupMembers.firstOrNull { it.userId == message.senderId }?.avatarObjectKey,
                        name = senderDisplayName,
                        token = accessToken,
                        avatarCacheRepository = avatarCacheRepository,
                        size = V4MessageAvatarSize,
                        modifier = senderClickModifier.testTag("message-avatar-${message.id}"),
                    )
                } else {
                    Spacer(Modifier.width(V4MessageAvatarSize))
                }
                Spacer(Modifier.width(6.dp))
            }
            if (failed && isSelf) {
                Box(Modifier.align(Alignment.CenterVertically)) { retryButton() }
                Spacer(Modifier.width(6.dp))
            }
            Column(
                modifier = Modifier.weight(1f, fill = false).widthIn(max = messageBlockMaxWidth),
                horizontalAlignment = if (isSelf) Alignment.End else Alignment.Start,
            ) {
                // 本地附件气泡（发送中/失败）：把上传上下文交给气泡内的媒体块/文件块渲染进度、取消与重试。
                val uploadContext =
                    if (isSelf && (message.status == MessageStatus.Pending || message.status == MessageStatus.Failed) &&
                        message.parts.any { (it.type == MessagePartType.Image || it.type == MessagePartType.Video || it.type == MessagePartType.File) && it.attachment != null }
                    ) {
                        remember(message.id, message.status, viewModel) {
                            BubbleUploadContext(
                                messageId = message.id,
                                status = message.status,
                                hub = viewModel.uploadProgressHub,
                                onCancel = { viewModel.cancelUpload(message.id) },
                                onRetry = { viewModel.resendMessage(message.id) },
                            )
                        }
                    } else {
                        null
                    }
                Box {
                    CompositionLocalProvider(LocalBubbleUpload provides uploadContext) {
                        if (kind == V4BubbleKind.Sticker || kind == V4BubbleKind.BigEmoji) {
                            BubblelessMessageContent(
                                message = message,
                                kind = kind,
                                isSelf = isSelf,
                                isHighlighted = isHighlighted,
                                uiState = uiState,
                                viewModel = viewModel,
                                footer = footerContent,
                                senderName = if (grouping.showSenderName(isGroup, isSelf)) senderDisplayName else null,
                                senderNameColor = colors.nameColors[v4SenderNameColorIndex(message.senderId, colors.nameColors.size)],
                                senderNameModifier = senderClickModifier.testTag("message-sender-name-${message.id}"),
                                interactive = selection == null,
                                onOpenActions = { onOpenMessageActions(message.id) },
                            )
                        } else
                        MessageBubble(
                            message = message,
                            currentUserId = currentUserId,
                            isSelf = isSelf,
                            isHighlighted = isHighlighted,
                            messageFontSize = messageFontSize,
                            uiState = uiState,
                            viewModel = viewModel,
                            onPreviewMedia = onPreviewMedia,
                            footer = footerContent,
                            isGroup = isGroup,
                            onOpenActions = { onOpenMessageActions(message.id) },
                            kind = kind,
                            palette = palette,
                            tail = grouping.showTail,
                            senderName = if (grouping.showSenderName(isGroup, isSelf)) senderDisplayName else null,
                            senderNameColor = colors.nameColors[v4SenderNameColorIndex(message.senderId, colors.nameColors.size)],
                            senderNameModifier = senderClickModifier.testTag("message-sender-name-${message.id}"),
                            interactive = selection == null,
                            searchQuery = searchQuery,
                            searchCurrent = searchCurrent,
                            senderContactFor = senderContactFor,
                            onOpenSenderContact = onOpenSenderContact,
                        )
                    }
                    if (isSelf && message.status == MessageStatus.Pending && uploadContext == null) {
                        MessageSendIndicator(
                            messageId = message.id,
                            progress = uiState.sendProgress[message.id],
                            modifier =
                                Modifier
                                    .align(Alignment.BottomStart)
                                    .offset(x = (-6).dp, y = 6.dp),
                        )
                    }
                }
                // 纯媒体气泡没有内边距、投票卡片自带布局：表情回应放在气泡下方；其余气泡画在气泡内。
                if (message.reactions.isNotEmpty() && (kind == V4BubbleKind.Media || kind == V4BubbleKind.Poll || kind == V4BubbleKind.Sticker || kind == V4BubbleKind.BigEmoji)) {
                    MessageReactionChips(message, palette = v4BubblePalette(colors, isSelf = false), modifier = Modifier.padding(top = 4.dp))
                }
            }
            if (failed && !isSelf) {
                Spacer(Modifier.width(6.dp))
                Box(Modifier.align(Alignment.CenterVertically)) { retryButton() }
            }
        }
    }
    if (selecting) {
        Box(
            Modifier
                .matchParentSize()
                .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Checkbox) { onToggleSelect(message) }
                .testTag("message-select-${message.id}"),
        )
        V4SelectionCircle(
            selected = message.id in selection!!,
            modifier = Modifier.align(Alignment.BottomStart).padding(start = 2.dp, bottom = 6.dp),
        )
    }
    }
}

/** 表情回应（原型 `.reaction`）：高 26 的胶囊，浅色底 + 强调色字；自己点过的为实底白字。 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun MessageReactionChips(message: ChatMessage, palette: V4BubblePalette, modifier: Modifier = Modifier) {
    FlowRow(
        modifier = modifier,
        horizontalArrangement = Arrangement.spacedBy(4.dp),
        verticalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        message.reactions.forEach { reaction ->
            val mine = reaction.hasSelf
            Row(
                modifier =
                    Modifier
                        .height(26.dp)
                        .background(if (mine) V4Theme.colors.accent else palette.accentSoft, RoundedCornerShape(999.dp))
                        .padding(start = 6.dp, end = 9.dp)
                        .testTag("reaction-${message.id}-${reaction.reactionKey.hashCode()}"),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                if (V4EmojiCatalog.asset(reaction.reactionKey) != null) V4EmojiGlyph(reaction.reactionKey, 18.dp) else Text(reaction.reactionKey, fontSize = 15.sp)
                Text(
                    reaction.count.toString(),
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = if (mine) Color.White else palette.accent,
                )
            }
        }
    }
}

@Composable
private fun MessageSendIndicator(
    messageId: String,
    progress: Float?,
    modifier: Modifier = Modifier,
) {
    var visible by remember(messageId) { mutableStateOf(false) }
    LaunchedEffect(messageId) {
        visible = false
        delay(300)
        visible = true
    }
    if (!visible) return
    val colors = V4Theme.colors
    val accent = colors.accent
    if (progress != null) {
        val percent = v4SendProgressPercent(progress)
        Box(
            modifier =
                modifier
                    .size(20.dp)
                    .background(colors.bg.copy(alpha = 0.96f), CircleShape)
                    .testTag("message-send-progress-$messageId"),
            contentAlignment = Alignment.Center,
        ) {
            Canvas(
                modifier =
                    Modifier
                        .fillMaxSize()
                        .padding(2.dp),
            ) {
                drawArc(
                    color = accent,
                    startAngle = -90f,
                    sweepAngle = 360f * progress.coerceIn(0f, 1f),
                    useCenter = false,
                    style = Stroke(width = 2.dp.toPx(), cap = StrokeCap.Round),
                )
            }
            Text(
                text = "$percent",
                fontSize = 7.sp,
                fontWeight = FontWeight.Bold,
                color = colors.accentStrong,
            )
        }
    } else {
        Box(
            modifier =
                modifier
                    .size(18.dp)
                    .background(colors.bg.copy(alpha = 0.96f), CircleShape)
                    .testTag("message-send-loading-$messageId"),
            contentAlignment = Alignment.Center,
        ) {
            com.redcode.im.androidapp.ui.v4.V4Spinner(size = 14.dp, strokeWidth = 2.dp)
        }
    }
}

/**
 * 静态气泡副本（长按菜单里的被选消息、置顶列表、已读详情）：与时间线同款气泡，不带头像、不响应长按。
 * 系统 / 撤回类消息为居中胶囊。
 */
@Composable
private fun MessagePreviewBubble(
    message: ChatMessage,
    currentUserId: String,
    summary: ChatSummary,
    messageFontSize: androidx.compose.ui.unit.TextUnit,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
) {
    val colors = V4Theme.colors
    val isSelf = message.senderId == currentUserId
    val isGroup = summary.roomType == ChatRoomType.Group
    when (val kind = v4BubbleKind(message, pollsAvailable = viewModel.pollRepository != null)) {
        V4BubbleKind.RecalledByAdmin -> V4TimelinePill(appString(R.string.message_recalled_by_admin))
        V4BubbleKind.Recalled -> V4TimelinePill(appString(R.string.message_deleted))
        V4BubbleKind.System -> V4TimelinePill(message.visibleText())
        else -> {
            val palette = v4BubblePalette(colors, isSelf)
            val profileAdminOnly by GroupMemberProfilePrivacy.adminOnlyFlow.collectAsState()
            val friendRemarks by FriendRemarks.flow.collectAsState()
            val senderName =
                if (isGroup && !isSelf) {
                    groupSenderDisplayName(message.senderId, message.senderName, uiState.groupMembers, profileAdminOnly, friendRemarks)
                        .withAccountDeletedTag(message.senderAccountDeleted)
                } else {
                    null
                }
            BoxWithConstraints(Modifier.fillMaxWidth()) {
                val maxBubble = minOf(maxWidth * 0.78f, 480.dp)
                Row(Modifier.fillMaxWidth(), horizontalArrangement = if (isSelf) Arrangement.End else Arrangement.Start) {
                    Box(Modifier.widthIn(max = maxBubble)) {
                        if (kind == V4BubbleKind.Sticker || kind == V4BubbleKind.BigEmoji) {
                            BubblelessMessageContent(
                                message = message,
                                kind = kind,
                                isSelf = isSelf,
                                isHighlighted = false,
                                uiState = uiState,
                                viewModel = viewModel,
                                footer = { metaColor ->
                                    MessageFooter(
                                        message = message,
                                        timeText = formatMessageTime(message.createdAt),
                                        isSelf = isSelf,
                                        isGroup = isGroup,
                                        metaColor = metaColor,
                                        onOpenReads = {},
                                    )
                                },
                                senderName = senderName,
                                senderNameColor = colors.nameColors[v4SenderNameColorIndex(message.senderId, colors.nameColors.size)],
                                senderNameModifier = Modifier,
                                interactive = false,
                                onOpenActions = {},
                            )
                        } else
                        MessageBubble(
                            message = message,
                            currentUserId = currentUserId,
                            isSelf = isSelf,
                            isHighlighted = false,
                            messageFontSize = messageFontSize,
                            uiState = uiState,
                            viewModel = viewModel,
                            onPreviewMedia = { _, _ -> },
                            footer = { metaColor ->
                                MessageFooter(
                                    message = message,
                                    timeText = formatMessageTime(message.createdAt),
                                    isSelf = isSelf,
                                    isGroup = isGroup,
                                    metaColor = metaColor,
                                    onOpenReads = {},
                                )
                            },
                            isGroup = isGroup,
                            kind = kind,
                            palette = palette,
                            tail = true,
                            senderName = senderName,
                            senderNameColor = colors.nameColors[v4SenderNameColorIndex(message.senderId, colors.nameColors.size)],
                            interactive = false,
                        )
                    }
                }
            }
        }
    }
}

/**
 * 气泡（v4，原型 `.bubble`）：圆角 18、一组末条带尾巴；内容自上而下为发送者名（群聊、组内首条）、
 * 转发来源、引用、正文（时间与状态内嵌在末行右下）、附件、译文、表情回应。
 * 纯图片 / 视频气泡没有内边距，时间叠在媒体右下角的深色胶囊上。
 * 长按气泡任意位置打开消息操作（长按正文里的链接等片段时打开片段操作）。
 */
@Composable
private fun MessageBubble(
    message: ChatMessage,
    currentUserId: String,
    isSelf: Boolean,
    isHighlighted: Boolean,
    messageFontSize: androidx.compose.ui.unit.TextUnit,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onPreviewMedia: (List<MediaPreviewItem>, Int) -> Unit,
    footer: @Composable (Color) -> Unit,
    isGroup: Boolean = false,
    onOpenActions: () -> Unit = {},
    kind: V4BubbleKind = V4BubbleKind.Text,
    palette: V4BubblePalette = v4BubblePalette(V4Theme.colors, isSelf),
    tail: Boolean = true,
    senderName: String? = null,
    senderNameColor: Color = palette.accent,
    senderNameModifier: Modifier = Modifier,
    /** false：多选中 / 菜单与置顶列表里的静态副本，长按不再打开菜单。 */
    interactive: Boolean = true,
    /** 会话内搜索：正文命中高亮；[searchCurrent] 为当前结果（实底高亮 + 气泡描边）。 */
    searchQuery: String? = null,
    searchCurrent: Boolean = false,
    /** 024 FR-009：群内点成员的判定（受限 / 不可联系 / 打开资料卡），与点发送者头像、名称同一入口。 */
    senderContactFor: ((String) -> GroupMemberTapAction?)? = null,
    onOpenSenderContact: (GroupMemberTapAction) -> Unit = {},
) {
    val colors = V4Theme.colors
    val messageActionsLabel = appString(R.string.message_actions)
    val bubbleStateLabel = appString(if (isHighlighted) R.string.highlighted else R.string.normal)
    val mediaBubble = kind == V4BubbleKind.Media || kind == V4BubbleKind.MediaCaption
    val shape = v4BubbleShape(isSelf, tail)
    val messageText = message.visibleText()
    val hasText = messageText.isNotBlank()
    // 群聊里的「@所有人」记号用强调色加粗；只改样式，不改文本（翻译/复制不受影响）。
    val mentionHighlightColor = colors.danger
    // 正文可点击片段（url/email/phone/card）只在本地识别，E2EE 解密后的正文同样适用。
    val textActions = LocalChatTextActions.current
    val textEntities = remember(messageText) { TextEntityDetector.detect(messageText) }
    // 收到的消息里 @到本人（账号 / 昵称）的片段同样高亮；成员资料未就绪时只高亮 @所有人。
    val selfMentionTokens = remember(uiState.groupMembers, currentUserId, isGroup) {
        if (isGroup) MentionMembers.selfTokens(uiState.groupMembers, currentUserId) else emptySet()
    }
    // 024 FR-009：@名字 按被 @ 成员（mentioned_user_ids）与群成员的账号 / 昵称对应；对应不到的（@所有人、已退群）不可点。
    val mentionSpans =
        remember(messageText, message.mentionedUserIds, uiState.groupMembers, isGroup, interactive) {
            if (isGroup && interactive) MentionMembers.resolveSpans(messageText, message.mentionedUserIds, uiState.groupMembers) else emptyList()
        }
    val latestSenderContactFor by rememberUpdatedState(senderContactFor)
    val latestOpenSenderContact by rememberUpdatedState(onOpenSenderContact)
    val onMentionClick: (String) -> Unit = remember { { userId -> latestSenderContactFor?.invoke(userId)?.let { latestOpenSenderContact(it) } } }
    // 正文里的自绘基础表情内联为静态图（FR-013），占位文字即表情原文，下标与复制不变。
    val messageEmojiRuns = remember(messageText) { v4InlineEmojiRuns(messageText) }
    val styledMessageText =
        remember(messageText, messageEmojiRuns, isGroup, selfMentionTokens, mentionHighlightColor, textEntities, palette, textActions, searchQuery, searchCurrent, colors, mentionSpans) {
            buildMessageRichText(
                text = messageText,
                mentionHighlightColor = mentionHighlightColor,
                mentionEnabled = isGroup,
                selfMentionTokens = selfMentionTokens,
                entities = textEntities,
                linkColor = palette.link,
                onEntityClick = textActions?.onEntityTap,
                underline = palette.linkUnderline,
                mentionSpans = mentionSpans,
                onMentionClick = onMentionClick,
            ).let { if (searchQuery.isNullOrBlank()) it else it.withV4SearchHighlights(searchQuery, searchCurrent, colors) }
                .let { v4WithInlineEmoji(it, messageEmojiRuns) }
        }
    val messageEmojiContent = rememberV4InlineEmojiContent(messageEmojiRuns)
    // 布局结果与坐标只供长按命中计算，不作为 state，避免每次布局触发重组。
    val messageTextLayout = remember { java.util.concurrent.atomic.AtomicReference<androidx.compose.ui.text.TextLayoutResult?>(null) }
    val textCoordinates = remember { java.util.concurrent.atomic.AtomicReference<androidx.compose.ui.layout.LayoutCoordinates?>(null) }
    val bubbleCoordinates = remember { java.util.concurrent.atomic.AtomicReference<androidx.compose.ui.layout.LayoutCoordinates?>(null) }
    val latestOnOpenActions by rememberUpdatedState(onOpenActions)
    // 长按片段弹出片段操作（链接可复制）；长按气泡其余位置打开消息操作面板（v3 面板，第二部分重绘）。
    val bubbleLongPress =
        if (!interactive) Modifier else remember(textEntities, textActions) {
            Modifier.messageTextLongPress { position ->
                val layout = messageTextLayout.get()
                val text = textCoordinates.get()?.takeIf { it.isAttached }
                val bubble = bubbleCoordinates.get()?.takeIf { it.isAttached }
                val entity =
                    if (layout != null && text != null && bubble != null) {
                        textEntityAt(textEntities, layout, text.localPositionOf(bubble, position))
                    } else {
                        null
                    }
                if (entity != null && textActions != null) textActions.onEntityLongPress(entity) else latestOnOpenActions()
            }
        }
    val textModifier = Modifier.onGloballyPositioned { textCoordinates.set(it) }
    val attachmentParts = message.parts.filter { it.type != MessagePartType.Text && it.attachment != null }
    val hasAttachments = attachmentParts.isNotEmpty()
    val mediaParts = attachmentParts.filter { it.type == MessagePartType.Image || it.type == MessagePartType.Video }
    val otherParts = attachmentParts - mediaParts.toSet()
    val hasTranslation =
        uiState.translation.items[message.id]?.let { it.original == message.translatableText() } == true
    // 发送前翻译：自己发出的消息，译文在上（正文）、原文在下（次要样式）；对方的消息恒不显示。
    val sentOriginal = message.originalText?.takeIf { isSelf && it.isNotBlank() && !message.isDeleted }
    val forwardSource =
        remember(message.rawJson) { v4ForwardSource(message.rawJson, adminOnly = GroupMemberProfilePrivacy.adminOnly) }
    val friendRemarks by FriendRemarks.flow.collectAsState()
    val textColor = palette.text
    val padded = Modifier.padding(horizontal = 10.dp)
    // 011 FR-022：收到 / 发出的链接预览卡片（本机“链接预览显示”关闭时只显示链接）。
    val linkPreview = message.linkPreview?.takeIf { kind == V4BubbleKind.Text && v4ShowLinkPreviewCard(it, V4Theme.appearance.linkPreviewDisplay) }

    val content: @Composable () -> Unit = {
        Column(
            modifier =
                when {
                    kind == V4BubbleKind.Poll -> Modifier.width(300.dp).padding(start = 10.dp, end = 10.dp, top = 6.dp, bottom = 6.dp)
                    mediaBubble -> Modifier.width(300.dp)
                    else -> Modifier.width(IntrinsicSize.Max).padding(top = 6.dp, bottom = 6.dp)
                },
        ) {
            // 发送者名与转发来源：媒体气泡里是图片上方的一小条（原型 `.media-head` / `.fwd.pad`）。
            val headPadding = if (mediaBubble) Modifier.padding(start = 10.dp, end = 10.dp, top = 6.dp, bottom = 2.dp) else if (kind == V4BubbleKind.Poll) Modifier else padded
            if (senderName != null) {
                Text(
                    senderName,
                    style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
                    color = senderNameColor,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = headPadding.padding(bottom = 1.dp).then(senderNameModifier),
                )
            }
            forwardSource?.let { source ->
                V4ForwardHeader(
                    name = friendAwareSenderName(source.senderId, source.senderName, friendRemarks),
                    palette = palette,
                    modifier = headPadding.padding(bottom = 2.dp).testTag("message-forward-${message.id}"),
                )
            }
            when (kind) {
                V4BubbleKind.Poll -> {
                    val pollId = message.pollId
                    val polls = viewModel.pollRepository
                    if (pollId != null && polls != null) {
                        val enabled by viewModel.pollCreationAllowed.collectAsStateWithLifecycle()
                        PollMessageCard(pollId, message.roomId, currentUserId, polls, enabled, v4 = palette)
                    }
                    Box(Modifier.align(Alignment.End).padding(top = 2.dp)) { footer(palette.meta) }
                }
                else -> {
                    if (mediaParts.isNotEmpty()) {
                        Box {
                            MediaAttachmentBlocks(
                                parts = mediaParts,
                                isSelf = isSelf,
                                uiState = uiState,
                                viewModel = viewModel,
                                onPreviewMedia = onPreviewMedia,
                            )
                            if (kind == V4BubbleKind.Media) {
                                // 纯媒体：时间叠在右下角的深色胶囊上（原型 `.photo > .meta`）。
                                Box(
                                    modifier =
                                        Modifier
                                            .align(Alignment.BottomEnd)
                                            .padding(8.dp)
                                            .background(Color.Black.copy(alpha = 0.45f), RoundedCornerShape(999.dp))
                                            .padding(horizontal = 6.dp, vertical = 3.dp)
                                            .testTag("media-footer-overlay-${message.id}"),
                                ) { footer(Color.White) }
                            }
                        }
                    }
                    val bodyModifier = if (mediaBubble) Modifier.padding(start = 10.dp, end = 10.dp, top = 6.dp, bottom = 8.dp) else padded
                    Column(modifier = if (kind == V4BubbleKind.Media) Modifier else bodyModifier) {
                        message.quotedMessage?.let { quote ->
                            V4QuoteCard(
                                senderName = friendAwareSenderName(quote.senderId, quote.senderName, friendRemarks),
                                text = quote.text.withoutAttachmentPlaceholders().ifBlank { localizeChatPreview(quote.text).orEmpty() },
                                palette = palette,
                                // 原消息不在已加载范围（本机缓存只留最近一段）时按上下文窗口取回再定位，不能点了没反应。
                                onClick = { viewModel.jumpToMessage(quote.id) },
                                modifier = Modifier.fillMaxWidth().padding(top = 2.dp, bottom = 4.dp).testTag("message-quote-${message.id}"),
                            )
                        }
                        otherParts.takeIf { it.isNotEmpty() }?.let { parts ->
                            AttachmentBlocks(
                                parts = parts,
                                isSelf = isSelf,
                                palette = palette,
                                uiState = uiState,
                                viewModel = viewModel,
                            )
                        }
                        when {
                            hasText && !hasTranslation && sentOriginal == null && linkPreview == null ->
                                // 短消息的时间/状态与正文末行同行，放不下再另起一行靠右（原型 `.meta { float: right }`）。
                                BubbleTextWithInlineFooter(
                                    text = messageText,
                                    styledText = styledMessageText,
                                    inlineContent = messageEmojiContent,
                                    fontSize = messageFontSize,
                                    lineHeight = (messageFontSize.value * 1.38f).sp,
                                    color = textColor,
                                    footer = { footer(palette.meta) },
                                    textModifier = textModifier,
                                    onTextLayout = { messageTextLayout.set(it) },
                                )
                            hasText -> {
                                Text(
                                    text = styledMessageText,
                                    inlineContent = messageEmojiContent,
                                    fontSize = messageFontSize,
                                    lineHeight = (messageFontSize.value * 1.38f).sp,
                                    color = textColor,
                                    onTextLayout = { messageTextLayout.set(it) },
                                    modifier = textModifier,
                                )
                                sentOriginal?.let { SentOriginalBlock(messageId = message.id, text = it, palette = palette) }
                                MessageTranslationBlock(message = message, uiState = uiState, viewModel = viewModel, isSelf = isSelf, v4 = palette)
                                linkPreview?.let { preview ->
                                    V4LinkPreviewCard(
                                        preview = preview,
                                        palette = palette,
                                        loadCover = viewModel::linkPreviewCover,
                                        onOpen = {
                                            textActions?.onEntityTap?.invoke(TextEntity(TextEntityType.Url, 0, preview.url.length, preview.url))
                                        },
                                        modifier = Modifier.fillMaxWidth().padding(top = 6.dp).testTag("link-preview-${message.id}"),
                                    )
                                }
                                Box(Modifier.align(Alignment.End).padding(top = 2.dp)) { footer(palette.meta) }
                            }
                            kind != V4BubbleKind.Media ->
                                // 只有附件（文件、语音）：时间单独一行靠右。
                                Box(Modifier.align(Alignment.End).padding(top = 2.dp)) { footer(palette.meta) }
                        }
                        if (message.reactions.isNotEmpty() && kind != V4BubbleKind.Media) {
                            MessageReactionChips(message, palette, modifier = Modifier.padding(top = 5.dp))
                        }
                    }
                }
            }
        }
    }
    val highlightColor = colors.accent.copy(alpha = 0.22f)
    Box(
        modifier =
            Modifier
                .then(if (isHighlighted) Modifier.background(highlightColor, RoundedCornerShape(22.dp)).padding(3.dp) else Modifier)
                .v4BubbleBackground(
                    color = palette.background,
                    isSelf = isSelf,
                    tail = tail,
                    shadow = colors.bubbleShadow,
                    // 媒体气泡不画尾巴（原型 `.bubble.media.tail::before { display: none }`）。
                    drawTail = tail && !mediaBubble,
                )
                .clip(shape)
                .then(if (searchCurrent) Modifier.border(2.dp, colors.accent, shape) else Modifier)
                .onGloballyPositioned { bubbleCoordinates.set(it) }
                .then(bubbleLongPress)
                .testTag(if (interactive) "message-bubble-${message.id}" else "message-bubble-copy-${message.id}")
                .semantics {
                    stateDescription = bubbleStateLabel
                    if (interactive) {
                        onLongClick(label = messageActionsLabel) {
                            latestOnOpenActions()
                            true
                        }
                    }
                },
    ) {
        content()
    }
}

/**
 * 无气泡消息（011 T027 2b）：贴纸（原型 `.sticker-msg`）与单发大表情（原型 `.big-emoji`）。
 * 名字 / 转发 / 时间用半透明胶囊，引用卡片垫在对方气泡色底上；长按打开消息菜单。
 */
@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun BubblelessMessageContent(
    message: ChatMessage,
    kind: V4BubbleKind,
    isSelf: Boolean,
    isHighlighted: Boolean,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    footer: @Composable (Color) -> Unit,
    senderName: String?,
    senderNameColor: Color,
    senderNameModifier: Modifier,
    interactive: Boolean,
    onOpenActions: () -> Unit,
) {
    val colors = V4Theme.colors
    val friendRemarks by FriendRemarks.flow.collectAsState()
    val forwardSource = remember(message.rawJson) { v4ForwardSource(message.rawJson, adminOnly = GroupMemberProfilePrivacy.adminOnly) }
    val messageActionsLabel = appString(R.string.message_actions)
    val latestOnOpenActions by rememberUpdatedState(onOpenActions)
    val longPress =
        if (interactive) {
            Modifier.combinedClickable(
                interactionSource = remember { MutableInteractionSource() },
                indication = null,
                onClick = {},
                onLongClick = { latestOnOpenActions() },
            )
        } else {
            Modifier
        }
    val quote = message.quotedMessage
    V4BubblelessMessage(
        isSelf = isSelf,
        senderName = senderName,
        senderNameColor = senderNameColor,
        senderNameModifier = senderNameModifier,
        forwardName = forwardSource?.let { friendAwareSenderName(it.senderId, it.senderName, friendRemarks) },
        quote =
            quote?.let { q ->
                {
                    Box(Modifier.widthIn(max = 240.dp).background(colors.bubbleIn, RoundedCornerShape(12.dp)).padding(4.dp)) {
                        V4QuoteCard(
                            senderName = friendAwareSenderName(q.senderId, q.senderName, friendRemarks),
                            text = q.text.withoutAttachmentPlaceholders().ifBlank { localizeChatPreview(q.text).orEmpty() },
                            palette = v4BubblePalette(colors, isSelf = false),
                            onClick = { viewModel.jumpToMessage(q.id) },
                            modifier = Modifier.testTag("message-quote-${message.id}"),
                        )
                    }
                }
            },
        footer = footer,
        reactions = null,
        modifier =
            Modifier
                .then(if (isHighlighted) Modifier.background(colors.accent.copy(alpha = 0.22f), RoundedCornerShape(22.dp)).padding(3.dp) else Modifier)
                .testTag(if (interactive) "message-bubble-${message.id}" else "message-bubble-copy-${message.id}")
                .semantics {
                    if (interactive) {
                        onLongClick(label = messageActionsLabel) {
                            latestOnOpenActions()
                            true
                        }
                    }
                },
    ) {
        when (kind) {
            V4BubbleKind.Sticker -> StickerMessageImage(message, uiState, viewModel, longPress.testTag("sticker-message-${message.id}"))
            else ->
                V4BigEmojiGlyphs(
                    assets = v4BigEmojiOf(message).orEmpty(),
                    animate = V4Theme.appearance.bigEmojiAnimation && interactive,
                    isSelf = isSelf,
                    onTap = if (interactive) ({}) else null,
                    onLongPress = if (interactive) ({ latestOnOpenActions() }) else null,
                    modifier = Modifier.testTag("big-emoji-${message.id}"),
                )
        }
    }
}

/** 贴纸图：与图片消息同一条下载 / 缓存链路（原图，不用缩略图），失败可重试。 */
@Composable
private fun StickerMessageImage(message: ChatMessage, uiState: ChatDetailUiState, viewModel: ChatDetailViewModel, modifier: Modifier) {
    val attachment = message.stickerPart?.attachment ?: return
    val localPath = resolvedAttachmentLocalPath(uiState = uiState, attachment = attachment, preferThumbnail = false)
    val status = uiState.attachmentCacheStatus[attachment.key]
    LaunchedEffect(attachment.key, localPath) {
        if (localPath == null && status != "缓存失败") viewModel.cacheAttachment(attachment)
    }
    val bitmap = rememberAttachmentImage(localPath, maxDimension = 512)
    V4StickerImage(
        bitmap = bitmap,
        loading = status == "缓存中" || (localPath == null && status == null),
        failed = status == "缓存失败",
        onRetry = { viewModel.cacheAttachment(attachment) },
        modifier = modifier,
    )
}

/**
 * v4 麦克风圆钮（原型 `.cbtn.send` 无文字时为 mic）：按下即开始录音，手指移动时报告窗口坐标（拖到覆盖层目标），
 * 松开结束；手势被系统取消时取消录音。
 */
@Composable
private fun V4VoiceHoldButton(
    onRecordStart: () -> Unit,
    onCancel: () -> Unit,
    onDrag: (Offset) -> Unit,
    onRelease: () -> Unit,
) {
    val colors = V4Theme.colors
    val description = appString(R.string.hold_to_record)
    var coordinates by remember { mutableStateOf<LayoutCoordinates?>(null) }
    val latestOnRecordStart by rememberUpdatedState(onRecordStart)
    val latestOnDrag by rememberUpdatedState(onDrag)
    val latestOnRelease by rememberUpdatedState(onRelease)
    val latestOnCancel by rememberUpdatedState(onCancel)
    Box(
        modifier =
            Modifier
                .size(44.dp)
                .v4ComposerGlass(colors, CircleShape)
                .clip(CircleShape)
                .onGloballyPositioned { coordinates = it }
                .pointerInput(Unit) {
                    awaitEachGesture {
                        val down = awaitFirstDown()
                        latestOnRecordStart()
                        var lastPosition = down.position
                        var completed = false
                        try {
                            while (true) {
                                val event = awaitPointerEvent()
                                val change = event.changes.firstOrNull { it.id == down.id } ?: break
                                if (!change.pressed) break
                                if (change.positionChanged()) {
                                    lastPosition = change.position
                                    coordinates?.let { latestOnDrag(it.localToWindow(lastPosition)) }
                                    change.consume()
                                }
                                if (event.changes.none { it.pressed }) break
                            }
                            coordinates?.let { latestOnDrag(it.localToWindow(lastPosition)) }
                            latestOnRelease()
                            completed = true
                        } finally {
                            if (!completed) latestOnCancel()
                        }
                    }
                }
                .semantics { contentDescription = description }
                .testTag("voice-record-button"),
        contentAlignment = Alignment.Center,
    ) {
        V4Icon(R.drawable.v4_ic_mic, contentDescription = null, tint = colors.text)
    }
}

/** 气泡里的文件、语音块（图片 / 视频由 [MediaAttachmentBlocks] 画在气泡顶部）。 */
@Composable
private fun AttachmentBlocks(
    parts: List<MessagePart>,
    isSelf: Boolean,
    palette: V4BubblePalette,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
) {
    val fileParts = parts.filter { it.type == MessagePartType.File }
    val audioParts = parts.filter { it.type == MessagePartType.Audio }
    Column(verticalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.padding(vertical = 2.dp)) {
        fileParts.forEach { part ->
            part.attachment?.let { attachment ->
                FileAttachmentBlock(
                    attachment = attachment,
                    isSelf = isSelf,
                    palette = palette,
                    uiState = uiState,
                    viewModel = viewModel,
                )
            }
        }
        audioParts.forEach { part ->
            part.attachment?.let { attachment ->
                VoiceAttachmentBlock(
                    attachment = attachment,
                    palette = palette,
                    uiState = uiState,
                    viewModel = viewModel,
                )
            }
        }
    }
}

/**
 * 图片 / 视频（原型 `.photo` / `.album`）：单张铺满 300 宽气泡（图片 3:2，视频 16:9）；
 * 多张为相册：2 张并排、3 张一大两小、4 张田字、更多三列，间隔 2dp。
 */
@Composable
private fun MediaAttachmentBlocks(
    parts: List<MessagePart>,
    isSelf: Boolean,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    onPreviewMedia: (List<MediaPreviewItem>, Int) -> Unit,
) {
    val media = parts.map { it to it.attachment }.filter { it.second != null }.map { it.first to it.second!! }
    val previewItems = media.map { MediaPreviewItem(type = it.first.type, attachment = it.second) }

    @Composable
    fun tile(index: Int, single: Boolean, modifier: Modifier) {
        val (part, attachment) = media[index]
        MediaTile(
            part = part,
            attachment = attachment,
            isSelf = isSelf,
            bubbleShape = RectangleShape,
            uiState = uiState,
            viewModel = viewModel,
            single = single,
            isVideo = part.type == MessagePartType.Video,
            previewItems = previewItems,
            previewIndex = index,
            onPreviewMedia = onPreviewMedia,
            modifier = modifier,
        )
    }
    val gap = 2.dp
    when (val layout = v4AlbumLayout(media.size)) {
        V4AlbumLayout.Single ->
            tile(0, true, Modifier.fillMaxWidth().aspectRatio(if (media.single().first.type == MessagePartType.Video) 16f / 9f else 3f / 2f))
        V4AlbumLayout.Pair ->
            Row(Modifier.fillMaxWidth().height(170.dp).testTag("media-collection-${media.size}"), horizontalArrangement = Arrangement.spacedBy(gap)) {
                tile(0, false, Modifier.weight(1f).fillMaxHeight())
                tile(1, false, Modifier.weight(1f).fillMaxHeight())
            }
        V4AlbumLayout.OneLargeTwoSmall ->
            Row(Modifier.fillMaxWidth().height(220.dp).testTag("media-collection-${media.size}"), horizontalArrangement = Arrangement.spacedBy(gap)) {
                tile(0, false, Modifier.weight(2f).fillMaxHeight())
                Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(gap)) {
                    tile(1, false, Modifier.weight(1f).fillMaxWidth())
                    tile(2, false, Modifier.weight(1f).fillMaxWidth())
                }
            }
        V4AlbumLayout.Grid2, V4AlbumLayout.Grid3 -> {
            val columns = if (layout == V4AlbumLayout.Grid2) 2 else 3
            val rowHeight = if (layout == V4AlbumLayout.Grid2) 129.dp else 100.dp
            Column(Modifier.fillMaxWidth().testTag("media-collection-${media.size}"), verticalArrangement = Arrangement.spacedBy(gap)) {
                media.indices.chunked(columns).forEach { row ->
                    Row(Modifier.fillMaxWidth().height(rowHeight), horizontalArrangement = Arrangement.spacedBy(gap)) {
                        row.forEach { index -> tile(index, false, Modifier.weight(1f).fillMaxHeight()) }
                        repeat(columns - row.size) { Spacer(Modifier.weight(1f)) }
                    }
                }
            }
        }
    }
}

@Composable
private fun MediaTile(
    part: MessagePart,
    attachment: MessageAttachment,
    isSelf: Boolean,
    bubbleShape: Shape,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
    single: Boolean,
    isVideo: Boolean,
    previewItems: List<MediaPreviewItem>,
    previewIndex: Int,
    onPreviewMedia: (List<MediaPreviewItem>, Int) -> Unit,
    modifier: Modifier = Modifier,
) {
    val localPath = resolvedAttachmentLocalPath(uiState = uiState, attachment = attachment, preferThumbnail = true)
    LaunchedEffect(attachment.thumbnailKey, attachment.key, localPath) {
        if (localPath == null && uiState.attachmentCacheStatus[attachment.thumbnailKey ?: attachment.key] != "缓存失败") {
            if (attachment.thumbnailKey?.isNotBlank() == true) {
                viewModel.cacheAttachmentThumbnail(attachment)
            } else if (!isVideo) {
                viewModel.cacheAttachment(attachment)
            }
        }
    }
    val bitmap = rememberAttachmentImage(
        localPath,
        refreshKey = uiState.attachmentCacheStatus[attachment.thumbnailKey],
        onDecodeFailure = { if (attachment.thumbnailKey != null) viewModel.markAttachmentThumbnailFailed(attachment) },
    )
    val playSize = if (single) 48.dp else 36.dp
    val playIconSize = if (single) 26.dp else 20.dp
    Box(
        modifier =
            modifier
                .clip(bubbleShape)
                .background(V4Theme.colors.bgSecondary)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {
                    onPreviewMedia(previewItems, previewIndex)
                }
                .testTag(if (isVideo) "media-video-${attachment.key.hashCode()}" else "media-image-${attachment.key.hashCode()}"),
    ) {
        if (bitmap != null) {
            Image(
                bitmap = bitmap,
                contentDescription = attachment.displayName,
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop,
            )
        } else {
            Box(modifier = Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
                val cacheLabel = uiState.attachmentCacheStatus[attachment.thumbnailKey ?: attachment.key]
                    if (cacheLabel == "缓存中") {
                    com.redcode.im.androidapp.ui.v4.V4Spinner(size = if (single) 28.dp else 22.dp)
                } else if (cacheLabel == "缓存失败") {
                    V4ChatChip(
                        text = appString(R.string.retry_download),
                        icon = R.drawable.v4_ic_refresh,
                        onClick = {
                            if (attachment.thumbnailKey?.isNotBlank() == true) viewModel.cacheAttachmentThumbnail(attachment)
                            else if (!isVideo) viewModel.cacheAttachment(attachment)
                        },
                        modifier = Modifier.testTag("retry-media-thumbnail-${attachment.key.hashCode()}"),
                    )
                } else {
                    V4Icon(
                        if (isVideo) R.drawable.v4_ic_video else R.drawable.v4_ic_image,
                        contentDescription = null,
                        tint = V4Theme.colors.textTertiary,
                        size = if (single) 32.dp else 24.dp,
                    )
                }
            }
        }
        if (isVideo && LocalBubbleUpload.current == null) {
            Box(
                modifier = Modifier.fillMaxSize(),
                contentAlignment = Alignment.Center,
            ) {
                Box(
                    modifier =
                        Modifier
                            .size(playSize)
                            .background(Color(0x8C0F172A), CircleShape)
                            .testTag("media-play-${attachment.key.hashCode()}"),
                    contentAlignment = Alignment.Center,
                ) {
                    V4Icon(R.drawable.v4_ic_play, contentDescription = appString(R.string.play_video), tint = Color.White, size = playIconSize)
                }
            }
            attachment.durationMs?.let { durationMs ->
                Text(
                    text = formatDurationMs(durationMs),
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Bold,
                    color = Color.White,
                    modifier =
                        Modifier
                            .align(Alignment.BottomEnd)
                            .padding(8.dp)
                            .background(Color(0x9915232A), RoundedCornerShape(6.dp))
                            .padding(horizontal = 6.dp, vertical = 2.dp),
                )
            }
        }
        LocalBubbleUpload.current?.let { upload ->
            MediaUploadOverlay(context = upload, compact = !single, modifier = Modifier.fillMaxSize())
        }
    }
}

/** 文件（原型 `.file`）：46dp 圆形图标（对方主色、己方气泡辅助色）+ 文件名（600）+ 大小与类型。 */
@Composable
private fun FileAttachmentBlock(
    attachment: MessageAttachment,
    isSelf: Boolean,
    palette: V4BubblePalette,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
) {
    val context = LocalContext.current
    val kindLabel = appString(v4FileKindLabel(attachment.name ?: attachment.key, attachment.mime))
    val localPath =
        resolvedAttachmentLocalPath(
            uiState = uiState,
            attachment = attachment,
            preferThumbnail = false,
        )
    var pendingOpen by remember(attachment.key) { mutableStateOf(false) }
    LaunchedEffect(localPath) {
        if (pendingOpen && !localPath.isNullOrBlank()) {
            pendingOpen = false
            context.openLocalFile(localPath, attachment.mime)
        }
    }
    val cacheLabel = uiState.attachmentCacheStatus[attachment.key]
    Row(
        modifier =
            Modifier
                .widthIn(min = 220.dp)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {
                    if (!localPath.isNullOrBlank()) {
                        context.openLocalFile(localPath, attachment.mime)
                    } else {
                        pendingOpen = true
                        viewModel.cacheAttachment(attachment)
                    }
                }
                .testTag("file-attachment-${attachment.key.hashCode()}"),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Box(
            modifier =
                Modifier
                    .size(46.dp)
                    .background(if (isSelf) V4Theme.colors.bubbleOutMeta else V4Theme.colors.accent, CircleShape)
                    .testTag("file-icon-${attachment.key.hashCode()}"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_file, contentDescription = null, tint = Color.White)
        }
        Spacer(Modifier.width(10.dp))
        Column(modifier = Modifier.weight(1f, fill = false)) {
            Text(
                text = attachment.displayName,
                style = V4Theme.typography.md.copy(fontWeight = FontWeight.SemiBold),
                color = palette.text,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            Text(
                text = buildString {
                    attachment.size?.let { append(formatBytes(it)) }
                    if (isNotEmpty()) append(" · ")
                    append(kindLabel)
                    if (cacheLabel == "缓存中") append(" · ").append(appString(R.string.caching))
                    if (cacheLabel == "缓存失败") append(" · ").append(appString(R.string.cache_failed))
                },
                style = V4Theme.typography.xs,
                color = palette.secondaryText,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            LocalBubbleUpload.current?.let { upload ->
                Spacer(Modifier.height(4.dp))
                FileUploadStatus(context = upload, isSelf = isSelf)
            }
        }
    }
}

/** 语音（原型 `.voice`）：42dp 主色圆形播放键 + 波形 + 时长。 */
@Composable
private fun VoiceAttachmentBlock(
    attachment: MessageAttachment,
    palette: V4BubblePalette,
    uiState: ChatDetailUiState,
    viewModel: ChatDetailViewModel,
) {
    val colors = V4Theme.colors
    val context = LocalContext.current
    val playback = uiState.audioPlaybackStatus[attachment.key]
    val playbackActionLabel = playback?.actionLabel ?: appString(R.string.play)
    val playbackStateLabel = playback?.label ?: appString(R.string.not_playing)
    val isPlaying = playback?.phase == AudioPlaybackPhase.Playing
    val cachedTranscript = remember(attachment.key) { viewModel.cachedVoiceTranscript(attachment.key) }
    val transcriptState = uiState.voiceMessageTranscripts[attachment.key]
    val isTranscriptBusy =
        transcriptState?.phase == VoiceMessageTranscriptPhase.LoadingAudio ||
            transcriptState?.phase == VoiceMessageTranscriptPhase.DownloadingModel ||
            transcriptState?.phase == VoiceMessageTranscriptPhase.Transcribing
    val isTranscriptExpanded = transcriptState?.expanded == true
    val hasCachedOrDone =
        (transcriptState?.phase == VoiceMessageTranscriptPhase.Success && !transcriptState.text.isNullOrBlank()) ||
            !cachedTranscript.isNullOrBlank()

    Column(modifier = Modifier.widthIn(min = 220.dp, max = 264.dp)) {
        Row(
            modifier =
                Modifier
                    .fillMaxWidth()
                    .clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                        enabled = playback?.phase != AudioPlaybackPhase.Loading,
                    ) {
                        viewModel.playOrPauseAudio(attachment)
                    }
                    .testTag("play-audio-${attachment.key.hashCode()}")
                    .semantics {
                        contentDescription = playbackActionLabel
                        stateDescription = playbackStateLabel
                    },
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(
                modifier =
                    Modifier
                        .size(42.dp)
                        .background(colors.accent, CircleShape)
                        .testTag("audio-playback-status-${attachment.key.hashCode()}"),
                contentAlignment = Alignment.Center,
            ) {
                if (playback?.phase == AudioPlaybackPhase.Loading) {
                    CircularProgressIndicator(
                        modifier = Modifier.size(18.dp),
                        strokeWidth = 2.dp,
                        color = Color.White,
                    )
                } else {
                    V4Icon(if (isPlaying) R.drawable.v4_ic_pause else R.drawable.v4_ic_play, contentDescription = null, tint = Color.White)
                }
            }
            Spacer(Modifier.width(10.dp))
            Column(verticalArrangement = Arrangement.spacedBy(3.dp), modifier = Modifier.weight(1f)) {
                VoiceWaveform(
                    playing = isPlaying,
                    color = colors.accent,
                    modifier = Modifier.width(168.dp).height(22.dp),
                )
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Text(
                        text = formatDurationMs(attachment.durationMs),
                        style = V4Theme.typography.xs,
                        color = colors.accent,
                    )
                    if (uiState.asrEnabled) {
                        val actionText =
                            when {
                                isTranscriptBusy -> appString(R.string.voice_transcribing_short)
                                isTranscriptExpanded && transcriptState.phase == VoiceMessageTranscriptPhase.Success ->
                                    appString(R.string.voice_transcript_collapse)
                                hasCachedOrDone -> appString(R.string.voice_transcript_view)
                                else -> appString(R.string.voice_transcribe_action)
                            }
                        Box(
                            modifier =
                                Modifier
                                    .clip(RoundedCornerShape(10.dp))
                                    .background(colors.accent.copy(alpha = 0.12f))
                                    .clickable(enabled = !isTranscriptBusy) {
                                        viewModel.transcribeVoiceMessage(attachment)
                                    }
                                    .padding(horizontal = 8.dp, vertical = 2.dp)
                                    .testTag("transcribe-audio-${attachment.key.hashCode()}"),
                        ) {
                            Text(
                                text = actionText,
                                style = V4Theme.typography.xs,
                                color = colors.accent,
                            )
                        }
                    }
                }
            }
        }
        if (transcriptState != null && transcriptState.expanded && transcriptState.phase != VoiceMessageTranscriptPhase.Idle) {
            Spacer(Modifier.height(8.dp))
            Box(
                modifier =
                    Modifier
                        .fillMaxWidth()
                        .height(0.5.dp)
                        .background(palette.meta.copy(alpha = 0.25f)),
            )
            Spacer(Modifier.height(6.dp))
            when (transcriptState.phase) {
                VoiceMessageTranscriptPhase.LoadingAudio -> {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        CircularProgressIndicator(modifier = Modifier.size(12.dp), strokeWidth = 1.5.dp, color = colors.accent)
                        Text(
                            text = appString(R.string.voice_transcript_loading_audio),
                            style = V4Theme.typography.xs,
                            color = palette.meta,
                        )
                    }
                }
                VoiceMessageTranscriptPhase.DownloadingModel -> {
                    val pct = (transcriptState.progress * 100).toInt().coerceIn(0, 100)
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text(
                            text =
                                if (!transcriptState.packLabel.isNullOrBlank()) {
                                    appString(R.string.voice_transcript_downloading_pack, transcriptState.packLabel, pct)
                                } else {
                                    appString(R.string.voice_transcript_downloading_model, pct)
                                },
                            style = V4Theme.typography.xs,
                            color = palette.meta,
                        )
                        LinearProgressIndicator(
                            progress = { transcriptState.progress.coerceIn(0f, 1f) },
                            modifier = Modifier.fillMaxWidth().height(3.dp).clip(RoundedCornerShape(2.dp)),
                            color = colors.accent,
                            trackColor = colors.accent.copy(alpha = 0.18f),
                        )
                    }
                }
                VoiceMessageTranscriptPhase.Transcribing -> {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                        CircularProgressIndicator(modifier = Modifier.size(12.dp), strokeWidth = 1.5.dp, color = colors.accent)
                        Text(
                            text = appString(R.string.voice_transcribing_short),
                            style = V4Theme.typography.xs,
                            color = palette.meta,
                        )
                    }
                }
                VoiceMessageTranscriptPhase.Success -> {
                    val body = transcriptState.text.orEmpty()
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
                        Text(
                            text = body,
                            style = V4Theme.typography.sm,
                            color = palette.text,
                            modifier = Modifier.testTag("audio-transcript-text-${attachment.key.hashCode()}"),
                        )
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.End,
                        ) {
                            Text(
                                text = appString(R.string.voice_transcript_copy),
                                style = V4Theme.typography.xs,
                                color = colors.accent,
                                modifier =
                                    Modifier
                                        .clickable {
                                            val cm = context.getSystemService(android.content.ClipboardManager::class.java)
                                            cm?.setPrimaryClip(android.content.ClipData.newPlainText("transcript", body))
                                        }
                                        .padding(horizontal = 4.dp, vertical = 2.dp),
                            )
                        }
                    }
                }
                VoiceMessageTranscriptPhase.Error -> {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            text = transcriptState.errorMessage ?: appString(R.string.g1_voice_transcribe_failed),
                            style = V4Theme.typography.xs,
                            color = colors.danger,
                            modifier = Modifier.weight(1f),
                        )
                        Spacer(Modifier.width(8.dp))
                        Text(
                            text = appString(R.string.retry),
                            style = V4Theme.typography.xs,
                            color = colors.accent,
                            modifier =
                                Modifier
                                    .clickable { viewModel.transcribeVoiceMessage(attachment) }
                                    .padding(horizontal = 4.dp, vertical = 2.dp),
                        )
                    }
                }
                VoiceMessageTranscriptPhase.Idle -> Unit
            }
        }
    }
}

/** 波形（原型 `.wave`）：34 根 3dp 宽的圆角条；未播放为主色 35%，播放时整体随进度起伏并换成主色实色。 */
@Composable
private fun VoiceWaveform(
    playing: Boolean,
    color: Color,
    modifier: Modifier = Modifier,
) {
    // 仅播放中挂载无限动画，避免时间线里每条静止语音气泡都常驻 Choreographer 回调。
    val progress =
        if (playing) {
            val transition = rememberInfiniteTransition(label = "voice-bubble-wave")
            val animated =
                transition.animateFloat(
                    initialValue = 0f,
                    targetValue = 1f,
                    animationSpec = infiniteRepeatable(tween(durationMillis = 900, easing = LinearEasing)),
                    label = "voice-bubble-progress",
                )
            animated.value
        } else {
            0f
        }
    val bars = remember { List(34) { index -> 0.25f + 0.7f * abs(sin(index * 1.7f)) } }
    Canvas(modifier = modifier) {
        val barWidth = 3.dp.toPx()
        val gapPx = ((size.width - barWidth * bars.size) / (bars.size - 1)).coerceAtLeast(0f)
        bars.forEachIndexed { index, value ->
            val scale =
                if (playing) {
                    0.85f + 0.4f * sin(progress * 2f * PI.toFloat() - index * 0.55f)
                } else {
                    1f
                }
            val height = (size.height * value * scale).coerceIn(4.dp.toPx(), size.height)
            drawRoundRect(
                color = if (playing) color else color.copy(alpha = 0.35f),
                topLeft = Offset(x = index * (barWidth + gapPx), y = size.height - height),
                size = Size(barWidth, height),
                cornerRadius = CornerRadius(2.dp.toPx()),
            )
        }
    }
}

internal fun resolvedAttachmentLocalPath(
    uiState: ChatDetailUiState,
    attachment: MessageAttachment,
    preferThumbnail: Boolean,
): String? {
    if (preferThumbnail) {
        val status = uiState.attachmentCacheStatus[attachment.thumbnailKey]
        status?.takeIf(::isUsableAttachmentPath)?.let { return it }
        attachment.thumbnailLocalPath
            ?.takeIf { status != "缓存失败" && status != "缓存中" }
            ?.takeIf { it.isNotBlank() }
            ?.takeIf(::isUsableAttachmentPath)
            ?.let { return it }
    }
    val keys =
        buildList {
            if (preferThumbnail) {
                attachment.thumbnailKey?.takeIf { it.isNotBlank() }?.let(::add)
            }
            add(attachment.key)
        }
    keys.forEach { key ->
        val cached = uiState.attachmentCacheStatus[key]
        if (
            !cached.isNullOrBlank() &&
            cached != "缓存中" &&
            cached != "缓存失败" &&
            cached != "已缓存" &&
            isUsableAttachmentPath(cached)
        ) {
            return cached
        }
    }
    return attachment.localPath?.takeIf { it.isNotBlank() }?.takeIf(::isUsableAttachmentPath)
}

private fun isUsableAttachmentPath(path: String): Boolean = File(path).isFile

@Composable
internal fun rememberAttachmentImage(
    localPath: String?, maxDimension: Int = 1024, refreshKey: String? = null,
    onDecodeFailure: () -> Unit = {},
): ImageBitmap? {
    val memKey = localPath?.let { "att:$it@$maxDimension" }
    var bitmap by remember(memKey, refreshKey) {
        mutableStateOf(com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memKey))
    }
    LaunchedEffect(localPath, memKey, refreshKey) {
        if (localPath == null || memKey == null) {
            bitmap = null
            return@LaunchedEffect
        }
        com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memKey)?.let {
            bitmap = it
            return@LaunchedEffect
        }
        CrashLog.instance.append("Media", "图片解码开始 path=$localPath maxDimension=$maxDimension")
        val decoded =
            withContext(Dispatchers.IO) {
                runCatchingCancellable { decodeSampledImage(localPath, maxDimension) }
                    .onSuccess { img ->
                        if (img != null) {
                            CrashLog.instance.append("Media", "图片解码成功 path=$localPath")
                        } else {
                            CrashLog.instance.append("Media", "图片解码失败：解码返回空 path=$localPath")
                        }
                    }
                    .onFailure { error ->
                        CrashLog.instance.append(
                            "Media",
                            "图片解码异常 ${error.javaClass.simpleName}: ${error.message} path=$localPath",
                        )
                    }
                    .getOrNull()
            }
        if (decoded != null) {
            com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.put(memKey, decoded)
            bitmap = decoded
        } else {
            bitmap = null
            if (refreshKey != "缓存中") onDecodeFailure()
        }
    }
    return bitmap
}

private suspend fun decodeSampledImage(path: String, maxDimension: Int = 1024): ImageBitmap? =
    withContext(Dispatchers.IO) {
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(path, bounds)
        var sampleSize = 1
        while (bounds.outWidth / (sampleSize * 2) >= maxDimension || bounds.outHeight / (sampleSize * 2) >= maxDimension) {
            sampleSize *= 2
        }
        // 解码后位图边长约为 2 * maxDimension；列表缩略图 2048、全屏预览 2560，
        // 避免低内存机型在解码峰值（原预览上限 4096 约 50MB）时 OOM 被系统杀进程
        val options = BitmapFactory.Options().apply { inSampleSize = sampleSize }
        BitmapFactory.decodeFile(path, options)?.asImageBitmap()
    }

private fun Context.openLocalFile(localPath: String, mime: String?) {
    val file = File(localPath)
    if (!file.isFile) return
    runCatching {
        val uri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
        val intent =
            Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mime ?: guessMimeFromName(file.name))
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            }
        startActivity(intent)
    }
}

private fun formatDurationMs(durationMs: Int?): String {
    val totalSeconds = (durationMs ?: 0) / 1000
    return "%02d:%02d".format(totalSeconds / 60, totalSeconds % 60)
}

/**
 * 编辑消息条（原型 `.cbar.glass[data-bar=edit]`）：铅笔图标 + “编辑消息”，下方是编辑框；右侧取消 / 保存（主色勾）。
 * 编辑草稿仍是独立字段（v3 行为），不复用主输入框。
 */
@Composable
private fun MessageEditBar(
    draft: String,
    onDraftChange: (String) -> Unit,
    onCancel: () -> Unit,
    onSave: () -> Unit,
    messageId: String,
) {
    val colors = V4Theme.colors
    V4ComposerContextBar(
        icon = R.drawable.v4_ic_edit,
        title = appString(R.string.edit_message),
        modifier = Modifier.testTag("message-edit-bar"),
        onClose = onCancel,
        closeDescription = appString(R.string.cancel),
        closeTag = "message-edit-cancel-$messageId",
        trailing = {
            V4CircleIconButton(
                icon = R.drawable.v4_ic_check,
                contentDescription = appString(R.string.save),
                onClick = onSave,
                enabled = draft.trim().isNotBlank(),
                filled = true,
                modifier = Modifier.testTag("message-edit-save-$messageId"),
            )
        },
    ) {
        Box(Modifier.fillMaxWidth().padding(top = 4.dp)) {
            if (draft.isEmpty()) {
                Text(appString(R.string.edited_message_content), style = V4Theme.typography.md, color = colors.textTertiary)
            }
            androidx.compose.foundation.text.BasicTextField(
                value = draft,
                onValueChange = onDraftChange,
                textStyle = V4Theme.typography.md.copy(color = colors.text),
                cursorBrush = androidx.compose.ui.graphics.SolidColor(colors.accent),
                minLines = 1,
                maxLines = 6,
                modifier = Modifier.fillMaxWidth().testTag("message-edit-input-$messageId"),
            )
        }
    }
}

/**
 * 会话内“聊天设置”条（聊天信息页“聊天设置”进入）：背景 / 字号 / 回车发送 / 自动下载四个 v4 胶囊，点按循环切换；
 * 右侧关闭。选项与切换规则沿用 v3。
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ChatSettingsBar(
    backgroundLabel: String,
    fontScale: Float,
    enterToSend: Boolean,
    autoDownloadMedia: Boolean,
    onCycleBackground: () -> Unit,
    onCycleFontScale: () -> Unit,
    onToggleEnterToSend: () -> Unit,
    onToggleAutoDownloadMedia: () -> Unit,
    onClose: () -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth().padding(start = 12.dp, end = 6.dp, top = 6.dp, bottom = 8.dp).testTag("chat-settings-bar"),
        verticalAlignment = Alignment.Top,
    ) {
        FlowRow(
            Modifier.weight(1f),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            V4ChatChip(
                text = appString(R.string.background_value, backgroundLabel),
                icon = R.drawable.v4_ic_palette,
                onClick = onCycleBackground,
                modifier = Modifier.agentAction("chat-background-cycle", appString(R.string.change_chat_background)),
            )
            V4ChatChip(
                text = appString(R.string.font_scale_value, v4FontScalePercent(fontScale)),
                icon = R.drawable.v4_ic_text_size,
                onClick = onCycleFontScale,
                modifier = Modifier.agentAction("chat-font-cycle", appString(R.string.change_chat_font_size)),
            )
            V4ChatChip(
                text = appString(R.string.enter_to_send_value, appString(if (enterToSend) R.string.enabled else R.string.disabled)),
                icon = R.drawable.v4_ic_keyboard,
                selected = enterToSend,
                onClick = onToggleEnterToSend,
                modifier = Modifier.agentAction("chat-enter-to-send-toggle", appString(R.string.toggle_enter_to_send)),
            )
            V4ChatChip(
                text = appString(R.string.auto_download_value, appString(if (autoDownloadMedia) R.string.enabled else R.string.disabled)),
                icon = R.drawable.v4_ic_download,
                selected = autoDownloadMedia,
                onClick = onToggleAutoDownloadMedia,
                modifier = Modifier.agentAction("chat-auto-download-toggle", appString(R.string.toggle_auto_download)),
            )
        }
        V4CircleIconButton(
            icon = R.drawable.v4_ic_close,
            contentDescription = appString(R.string.cancel),
            onClick = onClose,
            modifier = Modifier.testTag("chat-settings-bar-close"),
        )
    }
}

/** 群公告条（与置顶条同一版式）：喇叭图标 + 主色“群公告” + 一行内容 + 箭头；点按打开群公告页。 */
@Composable
private fun GroupAnnouncementBar(content: String, onOpen: (() -> Unit)?) {
    val colors = V4Theme.colors
    val separator = colors.separator
    Row(
        modifier =
            Modifier
                .fillMaxWidth()
                .heightIn(min = 46.dp)
                .drawBehind { drawLine(separator, Offset(0f, size.height), Offset(size.width, size.height), 1.dp.toPx()) }
                .clickable(remember { MutableInteractionSource() }, indication = null, enabled = onOpen != null, role = Role.Button) {
                    onOpen?.invoke()
                }
                .padding(horizontal = 12.dp, vertical = 6.dp)
                .testTag("group-announcement-summary"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        V4Icon(R.drawable.v4_ic_megaphone, contentDescription = null, size = 18.dp, tint = colors.accent)
        Column(Modifier.weight(1f)) {
            Text(
                appString(R.string.chat_group_announcement),
                style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold),
                color = colors.accent,
            )
            Text(
                content,
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
        if (onOpen != null) V4Icon(R.drawable.v4_ic_next, contentDescription = null, size = 16.dp, tint = colors.textTertiary)
    }
}

/** 引用条（原型 `.cbar.glass[data-bar=reply]`）：回复图标 + “回复 某人” + 一行被引用内容 + 关闭。 */
@Composable
private fun QuotedMessagePreview(quote: ChatMessage, onCancel: () -> Unit) {
    val friendRemarks by FriendRemarks.flow.collectAsState()
    V4ComposerContextBar(
        icon = R.drawable.v4_ic_reply,
        title = appString(R.string.reply_to, friendAwareSenderName(quote.senderId, quote.senderName, friendRemarks)),
        body = if (quote.isUnsupported) quote.visibleText() else quote.text.withoutAttachmentPlaceholders().ifBlank { localizeChatPreview(quote.text).orEmpty() },
        onClose = onCancel,
        closeDescription = appString(R.string.cancel_quote),
        modifier = Modifier.testTag("quoted-message-preview"),
    )
}

/**
 * 待发送的粘贴图片（iOS 收尾“待发送附件条 / 图片发送开关”）：缩略图 + “图片待发送”，下方“原图发送”开关，右侧移除。
 * 发送仍走输入栏的发送键。
 */
@Composable
private fun PastedImageBar(
    preview: ImageBitmap,
    sizeBytes: Long,
    sendOriginal: Boolean,
    onSendOriginalChange: (Boolean) -> Unit,
    preparing: Boolean,
    removeEnabled: Boolean,
    onRemove: () -> Unit,
) {
    val colors = V4Theme.colors
    V4ComposerContextBar(
        icon = R.drawable.v4_ic_image,
        title = appString(R.string.paste_image_pending),
        modifier = Modifier.testTag("pasted-image-pending"),
        leading = {
            Image(
                preview,
                contentDescription = appString(R.string.paste_image_pending),
                modifier = Modifier.size(44.dp).clip(RoundedCornerShape(8.dp)),
                contentScale = ContentScale.Crop,
            )
        },
        onClose = onRemove,
        closeEnabled = removeEnabled,
        closeDescription = appString(R.string.cancel),
        closeTag = "pasted-image-remove",
    ) {
        Row(
            Modifier.fillMaxWidth().padding(top = 4.dp).testTag("pasted-image-original-row"),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Text(
                text = if (sendOriginal) appString(R.string.image_send_original_size, formatFileSize(sizeBytes)) else appString(R.string.image_send_original),
                style = V4Theme.typography.xs,
                color = colors.textSecondary,
                modifier = Modifier.weight(1f),
            )
            com.redcode.im.androidapp.ui.v4.V4Switch(
                checked = sendOriginal,
                onCheckedChange = onSendOriginalChange,
                enabled = !preparing,
                modifier = Modifier.testTag("pasted-image-original-switch"),
            )
        }
    }
}

@OptIn(ExperimentalFoundationApi::class)
@Composable
private fun ChatComposer(
    inputState: TextFieldState,
    enterToSend: Boolean,
    isUploadingAttachment: Boolean,
    hasPastedImage: Boolean,
    onReceiveContent: (TransferableContent) -> TransferableContent?,
    isEmojiPanelVisible: Boolean,
    isStickerPanelVisible: Boolean,
    showMorePanel: Boolean,
    stickerPacks: List<StickerPack>,
    isLoadingStickers: Boolean,
    onToggleEmoji: () -> Unit,
    onToggleSticker: () -> Unit,
    onToggleMore: () -> Unit,
    onClosePanels: () -> Unit,
    onSend: () -> Boolean,
    onVoiceRecordStart: () -> Unit,
    onVoiceCancel: () -> Unit,
    onVoiceDrag: (Offset) -> Unit,
    onVoiceRelease: () -> Unit,
    isRecordingVoice: Boolean,
    onInsertEmoji: (String) -> Unit,
    onSendSticker: (StickerItem) -> Unit,
    canMentionAll: Boolean = false,
    mentionRoomType: ChatRoomType = ChatRoomType.Direct,
    mentionMembers: List<com.redcode.im.androidapp.core.model.RoomMember> = emptyList(),
    mentionSelfUserId: String = "",
    mentionAvatar: @Composable (com.redcode.im.androidapp.core.model.RoomMember) -> Unit = {},
    recentEmoji: List<V4EmojiAsset> = emptyList(),
    recentStickers: List<Pair<StickerPack, StickerItem>> = emptyList(),
    onBackspace: () -> Unit = {},
    onSendStickerFromPack: (StickerPack, StickerItem) -> Unit = { _, sticker -> onSendSticker(sticker) },
    onAddStickers: (() -> Unit)? = null,
    topBar: @Composable () -> Unit = {},
) {
    val focusManager = LocalFocusManager.current
    val context = LocalContext.current
    val fieldFocusRequester = remember { FocusRequester() }
    val density = LocalDensity.current
    @OptIn(ExperimentalLayoutApi::class)
    val imeTargetVisible by rememberUpdatedState(
        with(density) { WindowInsets.ime.getBottom(density) > 0 || WindowInsets.imeAnimationTarget.getBottom(density) > 0 },
    )
    val imeActionScope = rememberCoroutineScope()
    var lastImeActionAt by remember { mutableStateOf(0L) }
    var imeActionJob by remember { mutableStateOf<Job?>(null) }
    var pendingImeVisible by remember { mutableStateOf<Boolean?>(null) }
    fun hideKeyboard() {
        focusManager.clearFocus()
        context.findActivity()?.window?.let { window ->
            WindowCompat.getInsetsController(window, window.decorView).hide(WindowInsetsCompat.Type.ime())
        }
    }

    fun showKeyboard() {
        fieldFocusRequester.requestFocus()
        context.findActivity()?.window?.let { window ->
            WindowCompat.getInsetsController(window, window.decorView).show(WindowInsetsCompat.Type.ime())
        }
    }

    @OptIn(ExperimentalLayoutApi::class)
    fun requestImeVisible(visible: Boolean, immediate: Boolean = false) {
        pendingImeVisible = visible
        val now = SystemClock.uptimeMillis()
        val remaining = if (immediate) 0L else IME_ACTION_COOLDOWN_MS - (now - lastImeActionAt)
        imeActionJob?.cancel()
        imeActionJob =
            if (remaining > 0) {
                imeActionScope.launch {
                    delay(remaining)
                    val action = pendingImeVisible ?: return@launch
                    pendingImeVisible = null
                    lastImeActionAt = SystemClock.uptimeMillis()
                    if (action != imeTargetVisible) {
                        if (action) showKeyboard() else hideKeyboard()
                    }
                }
            } else {
                lastImeActionAt = now
                pendingImeVisible = null
                if (visible != imeTargetVisible) {
                    if (visible) showKeyboard() else hideKeyboard()
                }
                null
            }
    }

    val toggleEmoji = {
        if (isEmojiPanelVisible || isStickerPanelVisible) {
            onClosePanels()
            requestImeVisible(true)
        } else {
            onToggleEmoji()
            // 展开面板时立即收起输入法，避免面板底部被键盘动画遮挡。
            requestImeVisible(false, immediate = true)
        }
    }
    val toggleMore = {
        val opening = !showMorePanel
        onToggleMore()
        if (opening) {
            requestImeVisible(false, immediate = true)
        } else {
            requestImeVisible(true)
        }
    }

    // v4 输入栏（原型 `.cdock .crow`）：附件玻璃圆钮 + 玻璃胶囊输入框（内含表情键）+ 发送 / 语音圆钮，压在壁纸上。
    val v4Colors = V4Theme.colors
    // 附件面板是页面根上的底部面板（V4AttachSheet），这里只管表情 / 贴纸面板。
    val anyPanelOpen = isEmojiPanelVisible || isStickerPanelVisible
    val navigationInset =
        Modifier.windowInsetsPadding(
            WindowInsets.navigationBars
                .only(WindowInsetsSides.Bottom)
                .exclude(WindowInsets.ime),
        )
    Column {
            topBar()
            if (!isRecordingVoice) {
                MentionSuggestionPanel(
                    state = inputState,
                    roomType = mentionRoomType,
                    members = mentionMembers,
                    selfUserId = mentionSelfUserId,
                    canMentionAll = canMentionAll,
                    avatar = mentionAvatar,
                )
            }
            Row(
                modifier = Modifier.fillMaxWidth().padding(start = 10.dp, end = 10.dp, top = 6.dp, bottom = 8.dp),
                verticalAlignment = Alignment.Bottom,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                V4ComposerRoundButton(
                    icon = R.drawable.v4_ic_clip,
                    contentDescription = appString(R.string.more_actions),
                    selected = showMorePanel,
                    onClick = toggleMore,
                    modifier = Modifier.agentAction("composer-more", appString(if (showMorePanel) R.string.close_more_actions else R.string.open_more_actions)),
                )
                Row(
                        modifier =
                            Modifier
                                .weight(1f)
                                .heightIn(min = 44.dp)
                                .v4ComposerGlass(v4Colors, RoundedCornerShape(22.dp))
                                .padding(start = 16.dp, end = 4.dp)
                                .pointerInput(fieldFocusRequester) {
                                    detectTapGestures { fieldFocusRequester.requestFocus() }
                                }
                                .testTag("message-input-touch-target"),
                        verticalAlignment = Alignment.Bottom,
                    ) {
                        ChatComposerInput(
                            state = inputState,
                            enterToSend = enterToSend,
                            onSend = onSend,
                            onReceiveContent = onReceiveContent,
                            placeholder = appString(R.string.v4_chat_composer_hint),
                            modifier =
                                Modifier
                                    .weight(1f)
                                    .heightIn(min = 44.dp)
                                    .focusRequester(fieldFocusRequester)
                                    .onFocusChanged { state ->
                                        if (state.isFocused) {
                                            onClosePanels()
                                        }
                                    }
                                    .testTag("message-input"),
                        )
                        val emojiOpen = isEmojiPanelVisible || isStickerPanelVisible
                        Box(
                            modifier =
                                Modifier
                                    .padding(vertical = 4.dp)
                                    .size(36.dp)
                                    .clip(CircleShape)
                                    .clickable(onClick = toggleEmoji)
                                    .agentAction("emoji-toggle", appString(if (emojiOpen) R.string.close_emoji_panel else R.string.open_emoji_panel)),
                            contentAlignment = Alignment.Center,
                        ) {
                            V4Icon(
                                if (emojiOpen) R.drawable.v4_ic_keyboard else R.drawable.v4_ic_smile,
                                contentDescription = null,
                                tint = if (emojiOpen) v4Colors.accent else v4Colors.icon,
                            )
                        }
                    }
                when {
                    inputState.text.isNotEmpty() || hasPastedImage ->
                        // 有文字（或待发送的粘贴图片）时：主色实心发送键。
                        Box(Modifier.testTag("send-message")) {
                            V4ComposerRoundButton(
                                icon = R.drawable.v4_ic_send,
                                contentDescription = appString(R.string.send_message),
                                filled = true,
                                enabled = !isUploadingAttachment,
                                onClick = { onSend() },
                                modifier = Modifier.testTag("composer-send-surface"),
                            )
                        }
                    else ->
                        // v4（原型 `.cbtn.send` 无文字时）：按住麦克风直接录音，上滑到取消 / 锁定 / 转文字。
                        V4VoiceHoldButton(
                            onRecordStart = onVoiceRecordStart,
                            onCancel = onVoiceCancel,
                            onDrag = onVoiceDrag,
                            onRelease = onVoiceRelease,
                        )
                }
            }
        // 表情 / 贴纸面板为底色（原型 `.epanel { background: var(--bg) }`）；没有面板时这里只是导航栏留白，露出壁纸。
        Column(modifier = Modifier.fillMaxWidth().background(if (anyPanelOpen) v4Colors.bg else Color.Transparent).then(navigationInset)) {
            val panelEasing = CubicBezierEasing(0.2f, 0.8f, 0.2f, 1f)
            val activePanel =
                when {
                    isEmojiPanelVisible || isStickerPanelVisible -> ComposerPanel.Emoji
                    else -> null
                }
            AnimatedContent(
                targetState = activePanel,
                transitionSpec = {
                    (fadeIn(tween(160)) +
                            slideInVertically(tween(220, easing = panelEasing), initialOffsetY = { it / 4 }))
                        .togetherWith(
                            fadeOut(tween(160)) +
                                slideOutVertically(tween(220, easing = panelEasing), targetOffsetY = { it / 4 }),
                        )
                        .using(
                            // 面板高度交给外层 animateContentSize 连续测量，父级可用高度
                            // 随输入法收起变化时不会被 SizeTransform 的初始目标尺寸卡住。
                            SizeTransform(clip = false) { _, _ -> tween(0) },
                        )
                },
                modifier = Modifier.animateContentSize(animationSpec = tween(220, easing = panelEasing)),
                label = "composer-panel",
            ) {
                when (it) {
                    null -> Box(Modifier.height(0.dp))
                    ComposerPanel.Emoji ->
                        V4EmojiStickerPanel(
                            tab = if (isStickerPanelVisible) V4ComposerTab.Sticker else V4ComposerTab.Emoji,
                            onTab = { tab ->
                                when {
                                    tab == V4ComposerTab.Sticker && !isStickerPanelVisible -> onToggleSticker()
                                    tab == V4ComposerTab.Emoji && isStickerPanelVisible -> onToggleEmoji()
                                }
                            },
                            recentEmoji = recentEmoji,
                            onEmoji = onInsertEmoji,
                            onBackspace = onBackspace,
                            stickerPacks = stickerPacks,
                            recentStickers = recentStickers,
                            loadingStickers = isLoadingStickers,
                            canSendSticker = !isUploadingAttachment && inputState.composition == null,
                            onSticker = onSendStickerFromPack,
                            onAddStickers = onAddStickers,
                        )
                }
            }
        }
    }
}

/**
 * 转文字覆盖层：遮罩（`--overlay`）挡住下层点击，底部是 v4 转写面板（准备模型 / 识别中 / 结果 / 失败）。
 * 原 v3 覆盖层的“取消发送 / 转文字”拖放目标已由 v4 录音覆盖层承担。
 */
@Composable
private fun VoiceTranscriptionOverlay(
    transcription: VoiceTranscriptionState,
    onSendTranscription: () -> Unit,
    onCancelSendTranscription: () -> Unit,
    onDismissTranscription: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    Box(
        modifier =
            modifier
                .background(colors.overlay)
                .pointerInput(Unit) {
                    awaitPointerEventScope {
                        while (true) {
                            awaitPointerEvent().changes.forEach { it.consume() }
                        }
                    }
                }
                .testTag("voice-recording-overlay"),
    ) {
        VoiceTranscriptionPanel(
            state = transcription,
            onSend = onSendTranscription,
            onCancelSend = onCancelSendTranscription,
            onDismiss = onDismissTranscription,
            modifier =
                Modifier
                    .align(Alignment.BottomCenter)
                    .fillMaxWidth()
                    .navigationBarsPadding()
                    .padding(horizontal = 12.dp)
                    .padding(bottom = 96.dp)
                    .testTag("voice-transcription-panel"),
        )
    }
}

private fun chatBackgroundOption(backgroundKey: String): ChatBackgroundOption? =
    chatBackgroundOptions.firstOrNull { it.key == backgroundKey }

/** 会话“聊天设置”里选的纯色背景；默认（无颜色）为 null，聊天页用 v4 壁纸。 */
internal fun chatTimelineBackgroundColor(option: ChatBackgroundOption?): Color? =
    option?.colorArgb?.let(::Color)

internal fun Modifier.agentAction(tag: String, description: String): Modifier =
    testTag(tag).semantics { contentDescription = description }

private fun formatBytes(value: Long): String =
    when {
        value >= 1024L * 1024L -> "${value / 1024L / 1024L} MB"
        value >= 1024L -> "${value / 1024L} KB"
        else -> "$value B"
    }

private val messageTimeFormatter: DateTimeFormatter = DateTimeFormatter.ofPattern("HH:mm")

private fun formatMessageTime(value: Instant): String =
    messageTimeFormatter.format(value.atZone(ZoneId.systemDefault()))

private tailrec fun Context.findActivity(): Activity? =
    when (this) {
        is Activity -> this
        is ContextWrapper -> if (baseContext === this) null else baseContext.findActivity()
        else -> null
    }

private fun Context.openAppSettings() {
    runCatching {
        startActivity(
            Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS)
                .setData(Uri.fromParts("package", packageName, null))
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK),
        )
    }
}

private suspend fun readPastedImage(
    context: Context,
    uri: Uri,
    policy: com.redcode.im.androidapp.data.uploads.UploadPolicy,
): PendingPastedImage = withContext(Dispatchers.IO) {
    require(uri.scheme == "content")
    require(policy.maxAttachmentsPerMessage != 0)
    val imageLimit = requireNotNull(policy.maxSizeBytes("image"))
    val totalLimit = if (policy.maxTotalSizeMb > 0) policy.maxTotalSizeMb.toLong() * 1024 * 1024 else Long.MAX_VALUE
    val limit = minOf(imageLimit, totalLimit, 32L * 1024 * 1024)
    val bytes = context.contentResolver.openInputStream(uri)?.use { readPastedImage(it, limit) }
        ?: error(context.getString(R.string.attachment_read_failed))
    val mime = requireNotNull(pastedImageMime(bytes))
    require(policy.isMimeAllowed("image", mime))
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
    require(bounds.outWidth > 0 && bounds.outHeight > 0 && bounds.outMimeType == mime)
    val options = BitmapFactory.Options().apply {
        inSampleSize = com.redcode.im.androidapp.data.media.thumbnailSampleSize(bounds.outWidth, bounds.outHeight)
    }
    val bitmap = requireNotNull(BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options))
    PendingPastedImage(bytes, mime, bitmap.asImageBitmap())
}

private suspend fun readPickedAttachment(
    context: Context,
    uri: Uri,
    compressImages: Boolean,
    policy: com.redcode.im.androidapp.data.uploads.UploadPolicy?,
    encryptedUpload: Boolean = false,
    /** 011 T052：以文件形式发送（图片 / 视频也按文件消息、不压缩）。 */
    asFile: Boolean = false,
): AttachmentUploadPayload =
    withContext(Dispatchers.IO) {
        val resolver = context.contentResolver
        val reportedMime = resolver.getType(uri)
        val metadata = resolver.query(uri, null, null, null, null)?.use { cursor ->
            val nameIndex = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
            val sizeIndex = cursor.getColumnIndex(OpenableColumns.SIZE)
            if (cursor.moveToFirst()) {
                val name =
                    nameIndex
                        .takeIf { it >= 0 }
                        ?.let(cursor::getString)
                        ?.takeIf { it.isNotBlank() }
                val size =
                    sizeIndex
                        .takeIf { it >= 0 && !cursor.isNull(it) }
                        ?.let(cursor::getLong)
                        ?.takeIf { it >= 0L }
                name to size
            } else {
                null
            }
        }
        val displayName = metadata?.first ?: uri.lastPathSegment?.substringAfterLast('/') ?: "attachment-${System.currentTimeMillis()}"
        // 系统给出 octet-stream/空类型时按扩展名补全，再据此决定走哪个通道。
        val mime = resolveMime(reportedMime, displayName)
        val partType = pickedAttachmentSendType(mime, displayName, asFile)
        val willCompress = compressImages && partType == MessagePartType.Image
        // 复制/读取前先按 policy（及 E2EE 整体加密上限）预检；明文大文件走流式复制 + 分片上传，不进内存。
        val wirePartType =
            when (partType) {
                MessagePartType.Image -> "image"
                MessagePartType.Video -> "video"
                MessagePartType.Audio -> "audio"
                else -> "file"
            }
        policy?.preReadError(
            partType = when (partType) {
                MessagePartType.Image -> "image"
                MessagePartType.Video -> "video"
                MessagePartType.Audio -> "audio"
                else -> "file"
            },
            sizeBytes = metadata?.second,
            willCompressImage = willCompress,
            encryptedUpload = encryptedUpload,
        )?.let { throw IllegalArgumentException(it) }
        if (partType != MessagePartType.Image) {
            return@withContext readPickedStreamedAttachment(
                context = context,
                uri = uri,
                displayName = displayName,
                mime = mime,
                wirePartType = wirePartType,
                policy = policy,
                encryptedUpload = encryptedUpload,
            )
        }
        // 提供方不给大小（或给的不实）时也不能整份无上限读入内存：按上限流式读取，超出即报“图片过大”。
        val readLimit = pickedImageReadLimit(policy?.maxSizeBytes("image"), willCompress)
        val rawBytes =
            try {
                resolver.openInputStream(uri)?.use { input -> readPastedImage(input, readLimit) }
                    ?: error(context.getString(R.string.attachment_read_failed))
            } catch (_: PastedImageTooLargeException) {
                throw IllegalArgumentException(context.getString(R.string.attachment_image_too_large, readLimit / (1024 * 1024)))
            } catch (_: PastedImageEmptyException) {
                error(context.getString(R.string.attachment_read_failed))
            }
        if (metadata?.second != null && metadata.second != rawBytes.size.toLong()) {
            RedCodeChatTrace.append(
                "attachment stage=picker-size-mismatch name=${metadata.first ?: "unknown"} metadata=${metadata.second} actual=${rawBytes.size}",
            )
        }
        val fileName = displayName
        val compression =
            if (partType == MessagePartType.Image) {
                prepareImageForSend(rawBytes, fileName.sanitizeFileName(), mime, original = !compressImages)
            } else {
                null
            }
        val bytes = compression?.bytes ?: rawBytes
        val sendMime = compression?.mime ?: mime
        val safeFileName = compression?.fileName ?: fileName.sanitizeFileName()
        val localFile = cachePickedAttachment(context.cacheDir, safeFileName, bytes)
        val isVideo =
            mime.startsWith("video/") ||
                safeFileName.endsWith(".mp4", ignoreCase = true) ||
                safeFileName.endsWith(".mov", ignoreCase = true)
        val thumbnail =
            if (isVideo) {
                VideoThumbnailExtractor.extract(
                    context = context,
                    uri = uri,
                    directory = File(context.cacheDir, "redcode-video-thumbs"),
                )
            } else if (sendMime.startsWith("image/")) {
                ImageThumbnailExtractor.extract(bytes, File(context.cacheDir, "redcode-image-thumbs"))
            } else {
                null
            }
        if (isVideo || requiresImageThumbnail(sendMime)) {
            checkNotNull(thumbnail) { context.getString(R.string.thumbnail_generation_failed) }
        }
        AttachmentUploadPayload(
            bytes = bytes,
            fileName = safeFileName,
            mime = sendMime,
            size = bytes.size.toLong(),
            width = compression?.width,
            height = compression?.height,
            localPath = localFile.absolutePath,
            videoThumbnail = thumbnail,
        )
    }

/**
 * 视频/音频/文件：流式复制到应用缓存（固定内存），载荷只带文件引用，上传时再按需流式读取。
 * 复制过程中同样强制 policy / E2EE 上限，防止选择器给出的 size 缺失或不实。
 */
private suspend fun readPickedStreamedAttachment(
    context: Context,
    uri: Uri,
    displayName: String,
    mime: String,
    wirePartType: String,
    policy: com.redcode.im.androidapp.data.uploads.UploadPolicy?,
    encryptedUpload: Boolean,
): AttachmentUploadPayload {
    val safeFileName = displayName.sanitizeFileName()
    val limit =
        listOfNotNull(
            policy?.maxSizeBytes(wirePartType),
            com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES.takeIf { encryptedUpload },
        ).minOrNull()
    val localFile =
        (context.contentResolver.openInputStream(uri) ?: error(context.getString(R.string.attachment_read_failed))).use { input ->
            cachePickedAttachmentStreaming(
                cacheDirectory = context.cacheDir,
                fileName = safeFileName,
                input = input,
                maxBytes = limit,
                limitMessage = {
                    val mb = (limit ?: 0L) / (1024L * 1024L)
                    if (encryptedUpload && limit == com.redcode.im.androidapp.data.uploads.UploadPolicy.MAX_E2EE_ATTACHMENT_BYTES) {
                        context.getString(R.string.attachment_too_large_for_e2ee, mb)
                    } else {
                        context.getString(R.string.g3_attachment_too_large, mb)
                    }
                },
            )
        }
    try {
        require(localFile.length() > 0L) { context.getString(R.string.attachment_read_failed) }
        val isVideo =
            mime.startsWith("video/") ||
                safeFileName.endsWith(".mp4", ignoreCase = true) ||
                safeFileName.endsWith(".mov", ignoreCase = true)
        val thumbnail =
            if (isVideo) {
                VideoThumbnailExtractor.extract(
                    context = context,
                    uri = uri,
                    directory = File(context.cacheDir, "redcode-video-thumbs"),
                ) ?: error(context.getString(R.string.thumbnail_generation_failed))
            } else {
                null
            }
        return AttachmentUploadPayload(
            fileName = safeFileName,
            mime = mime,
            size = localFile.length(),
            localPath = localFile.absolutePath,
            sourceFile = localFile,
            videoThumbnail = thumbnail,
        )
    } catch (failure: Throwable) {
        localFile.parentFile?.deleteRecursively()
        throw failure
    }
}

private fun String.sanitizeFileName(): String {
    val sanitized = replace(Regex("[^A-Za-z0-9._\\-]"), "_")
    return sanitized.takeIf { it.isNotBlank() } ?: "attachment-${System.currentTimeMillis()}"
}

/** 空会话问候表情（原型 `ce-greet`）。 */
private const val V4_GREETING_EMOJI = "👋"

/** 011 T052：“以文件形式发送”时一律按文件消息发送，否则按类型推断。 */
internal fun pickedAttachmentSendType(mime: String?, fileName: String, asFile: Boolean): MessagePartType =
    if (asFile) MessagePartType.File else inferPickedAttachmentType(mime, fileName)

private fun inferPickedAttachmentType(mime: String?, fileName: String): MessagePartType =
    when {
        mime?.startsWith("image/") == true -> MessagePartType.Image
        mime?.startsWith("video/") == true -> MessagePartType.Video
        mime?.startsWith("audio/") == true -> MessagePartType.Audio
        fileName.endsWith(".png", ignoreCase = true) ||
            fileName.endsWith(".jpg", ignoreCase = true) ||
            fileName.endsWith(".jpeg", ignoreCase = true) ||
            fileName.endsWith(".gif", ignoreCase = true) ||
            fileName.endsWith(".webp", ignoreCase = true) -> MessagePartType.Image
        fileName.endsWith(".mp4", ignoreCase = true) ||
            fileName.endsWith(".mov", ignoreCase = true) -> MessagePartType.Video
        fileName.endsWith(".mp3", ignoreCase = true) ||
            fileName.endsWith(".m4a", ignoreCase = true) ||
            fileName.endsWith(".wav", ignoreCase = true) -> MessagePartType.Audio
        else -> MessagePartType.File
    }

internal fun requiresImageThumbnail(mime: String): Boolean = mime.lowercase() in setOf(
    "image/jpeg", "image/png", "image/webp", "image/gif", "image/bmp",
)
