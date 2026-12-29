package com.redcode.im.androidapp.feature.roomprofile

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.compose.runtime.SideEffect
import androidx.lifecycle.repeatOnLifecycle

import android.content.Context
import android.content.Intent
import android.net.Uri
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.core.content.FileProvider
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.data.chat.ChatMuteDuration
import com.redcode.im.androidapp.data.chat.activeMutedUntil
import com.redcode.im.androidapp.data.chat.isEffectivelyMuted
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.media.formatFileSize
import com.redcode.im.androidapp.data.media.guessMimeFromName
import com.redcode.im.androidapp.data.roommedia.RoomMediaItem
import com.redcode.im.androidapp.data.roommedia.RoomMediaItemType
import com.redcode.im.androidapp.data.roommedia.RoomMediaKind
import com.redcode.im.androidapp.data.roommedia.RoomMediaListState
import com.redcode.im.androidapp.data.roomprefs.RoomTranslatePeerLangs
import com.redcode.im.androidapp.data.roomprefs.RoomTranslateMode
import com.redcode.im.androidapp.data.roomprefs.normalizeRoomPeerLang
import com.redcode.im.androidapp.feature.chat.ImagePreviewPage
import com.redcode.im.androidapp.feature.chat.VideoPreviewPage
import com.redcode.im.androidapp.feature.chat.rememberAttachmentImage
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4ActionSheet
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4SegmentItem
import com.redcode.im.androidapp.ui.v4.V4SegmentedControl
import com.redcode.im.androidapp.ui.v4.V4SettingsRow
import com.redcode.im.androidapp.ui.v4.V4SheetAction
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import java.io.File
import java.time.Instant
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch

// region 定时静音（019 FR-020）

/**
 * 静音快捷按钮：未静音时弹出时长选择（1 小时 / 8 小时 / 1 天 / 7 天 / 永久），已静音时直接取消静音。
 * 没有 [RoomProfileServices]（内存环境）时退回旧的开关回调 [fallbackToggle]。
 */
@Stable
class RoomMuteController internal constructor(
    private val services: RoomProfileServices?,
    private val scope: CoroutineScope,
    private val fallbackToggle: (ChatSummary) -> Unit,
    private val onMessage: (String) -> Unit,
) {
    var sheetChat by mutableStateOf<ChatSummary?>(null)
        private set

    fun onQuickAction(chat: ChatSummary) {
        if (chat.isEffectivelyMuted()) unmute(chat) else openSheet(chat)
    }

    fun openSheet(chat: ChatSummary) {
        if (services == null) fallbackToggle(chat) else sheetChat = chat
    }

    fun dismiss() {
        sheetChat = null
    }

    fun mute(chat: ChatSummary, duration: ChatMuteDuration) {
        sheetChat = null
        val repository = services?.chatRepository ?: return fallbackToggle(chat)
        scope.launch {
            runCatchingCancellable { repository.muteChat(chat.roomId, duration.seconds) }
                .onSuccess { onMessage(AppText.string(R.string.v4_019p_toast_muted)) }
                .onFailure { if (it is CancellationException) throw it; onMessage(AppText.string(R.string.v4_019p_mute_failed)) }
        }
    }

    fun unmute(chat: ChatSummary) {
        val repository = services?.chatRepository ?: return fallbackToggle(chat)
        scope.launch {
            runCatchingCancellable { repository.setChatMuted(chat.roomId, muted = false) }
                .onSuccess { onMessage(AppText.string(R.string.v4_019p_toast_unmuted)) }
                .onFailure { if (it is CancellationException) throw it; onMessage(AppText.string(R.string.v4_019p_mute_failed)) }
        }
    }
}

@Composable
fun rememberRoomMuteController(fallbackToggle: (ChatSummary) -> Unit, onMessage: (String) -> Unit): RoomMuteController {
    val services = LocalRoomProfileServices.current
    val scope = rememberCoroutineScope()
    return remember(services, scope) { RoomMuteController(services, scope, fallbackToggle, onMessage) }
}

@Composable
fun BoxScope.V4RoomMuteSheet(controller: RoomMuteController) {
    var last by remember { mutableStateOf<ChatSummary?>(null) }
    controller.sheetChat?.let { last = it }
    val chat = last
    V4ActionSheet(
        visible = controller.sheetChat != null,
        title = appString(R.string.v4_019p_mute_title),
        onDismiss = controller::dismiss,
        cancelLabel = appString(R.string.v4_action_cancel),
        actions =
            ChatMuteDuration.entries.map { duration ->
                V4SheetAction(appString(duration.labelRes())) { chat?.let { controller.mute(it, duration) } }
            },
    )
}

private fun ChatMuteDuration.labelRes(): Int =
    when (this) {
        ChatMuteDuration.OneHour -> R.string.v4_019p_mute_1h
        ChatMuteDuration.EightHours -> R.string.v4_019p_mute_8h
        ChatMuteDuration.OneDay -> R.string.v4_019p_mute_1d
        ChatMuteDuration.SevenDays -> R.string.v4_019p_mute_7d
        ChatMuteDuration.Forever -> R.string.v4_019p_mute_forever
    }

/** 每 30 秒刷新的“现在”，让定时静音到期后本地立即显示为未静音。 */
@Composable
fun rememberMuteClock(): Instant {
    var now by remember { mutableStateOf(Instant.now()) }
    val lifecycleOwner = androidx.lifecycle.compose.LocalLifecycleOwner.current
    LaunchedEffect(lifecycleOwner) {
        lifecycleOwner.lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
            now = Instant.now()
            while (true) {
                delay(30_000)
                now = Instant.now()
            }
        }
    }
    return now
}

/** “静音至 …”（定时静音生效中）；永久静音、未静音或已到期为 null。 */
@Composable
fun roomMutedUntilText(chat: ChatSummary?, now: Instant): String? {
    val until = chat?.activeMutedUntil(now) ?: return null
    val formatted = DateTimeFormatter.ofLocalizedDateTime(FormatStyle.SHORT).withZone(ZoneId.systemDefault()).format(until)
    return appString(R.string.v4_019p_muted_until, formatted)
}

// endregion

// region 按会话自动翻译（019 FR-030）

@Stable
class RoomTranslationController internal constructor(
    private val services: RoomProfileServices?,
    private val scope: CoroutineScope,
    private val onMessage: (String) -> Unit,
) {
    var modeSheet by mutableStateOf<ChatSummary?>(null)
        private set
    var langSheet by mutableStateOf<ChatSummary?>(null)
        private set
    var saving by mutableStateOf(false)
        private set

    /** 保存成功、会话列表尚未刷新时的本地显示值（roomId → mode, peerLang）。 */
    private val overrides = mutableStateMapOf<String, Pair<RoomTranslateMode, String?>>()

    val available: Boolean get() = services != null

    fun mode(chat: ChatSummary): RoomTranslateMode = overrides[chat.roomId]?.first ?: RoomTranslateMode.fromWire(chat.translateMode)

    fun peerLang(chat: ChatSummary): String? = if (overrides.containsKey(chat.roomId)) overrides[chat.roomId]?.second else normalizeRoomPeerLang(chat.translatePeerLang)

    fun openMode(chat: ChatSummary) { modeSheet = chat }

    fun openLang(chat: ChatSummary) { langSheet = chat }

    fun dismiss() {
        modeSheet = null
        langSheet = null
    }

    fun save(chat: ChatSummary, mode: RoomTranslateMode, peerLang: String?) {
        dismiss()
        val current = services ?: return
        if (saving) return
        saving = true
        scope.launch {
            runCatchingCancellable {
                current.translationPreferences.update(chat.roomId, mode, peerLang)
                overrides[chat.roomId] = mode to normalizeRoomPeerLang(peerLang)
                current.chatRepository.refreshChats()
            }.onSuccess {
                onMessage(AppText.string(R.string.v4_019p_translate_saved))
            }.onFailure {
                if (it is CancellationException) throw it
                onMessage(AppText.string(R.string.v4_019p_translate_failed))
            }
            saving = false
        }
    }
}

@Composable
fun rememberRoomTranslationController(onMessage: (String) -> Unit): RoomTranslationController {
    val services = LocalRoomProfileServices.current
    val scope = rememberCoroutineScope()
    return remember(services, scope) { RoomTranslationController(services, scope, onMessage) }
}

/** 是否显示按会话翻译设置：只在权益开通自动翻译设置时显示（中文特供能力）。 */
@Composable
fun roomTranslationVisible(controller: RoomTranslationController): Boolean {
    val entitlements by AccountEntitlements.flow.collectAsState()
    return controller.available && entitlements.showsAutoTranslateSettings
}

/** “自动翻译”分组：模式（跟随账号 / 开启 / 关闭）+ 对方语言（关闭时隐藏）。无权益时不渲染。 */
@Composable
fun V4RoomTranslationSection(controller: RoomTranslationController, chat: ChatSummary?, modifier: Modifier = Modifier) {
    if (chat == null || !roomTranslationVisible(controller)) return
    val mode = controller.mode(chat)
    V4Section(modifier = modifier.testTag("room-translate-section")) {
        V4SettingsRow(
            R.drawable.v4_ic_translate,
            V4IconTint.Blue,
            appString(R.string.v4_019p_translate_title),
            trailing = V4RowTrailing.Value(appString(mode.labelRes()), chevron = true),
            enabled = !controller.saving,
            onClick = { controller.openMode(chat) },
            modifier = Modifier.testTag("room-translate-mode"),
        )
        if (mode != RoomTranslateMode.Off) {
            V4SettingsRow(
                R.drawable.v4_ic_globe,
                V4IconTint.Green,
                appString(R.string.v4_019p_translate_peer_lang),
                divider = true,
                trailing = V4RowTrailing.Value(appString(peerLangLabelRes(controller.peerLang(chat))), chevron = true),
                enabled = !controller.saving,
                onClick = { controller.openLang(chat) },
                modifier = Modifier.testTag("room-translate-peer-lang"),
            )
        }
    }
}

@Composable
fun BoxScope.V4RoomTranslationSheets(controller: RoomTranslationController) {
    var lastMode by remember { mutableStateOf<ChatSummary?>(null) }
    var lastLang by remember { mutableStateOf<ChatSummary?>(null) }
    controller.modeSheet?.let { lastMode = it }
    controller.langSheet?.let { lastLang = it }
    V4ActionSheet(
        visible = controller.modeSheet != null,
        title = appString(R.string.v4_019p_translate_title),
        onDismiss = controller::dismiss,
        cancelLabel = appString(R.string.v4_action_cancel),
        actions =
            RoomTranslateMode.entries.map { mode ->
                V4SheetAction(appString(mode.labelRes())) {
                    lastMode?.let { chat -> controller.save(chat, mode, controller.peerLang(chat)) }
                }
            },
    )
    V4ActionSheet(
        visible = controller.langSheet != null,
        title = appString(R.string.v4_019p_translate_peer_lang),
        onDismiss = controller::dismiss,
        cancelLabel = appString(R.string.v4_action_cancel),
        actions =
            RoomTranslatePeerLangs.map { lang ->
                V4SheetAction(appString(peerLangLabelRes(lang))) {
                    lastLang?.let { chat -> controller.save(chat, controller.mode(chat), lang) }
                }
            },
    )
}

private fun RoomTranslateMode.labelRes(): Int =
    when (this) {
        RoomTranslateMode.FollowAccount -> R.string.v4_019p_translate_follow
        RoomTranslateMode.On -> R.string.v4_019p_translate_on
        RoomTranslateMode.Off -> R.string.v4_019p_translate_off
    }

private fun peerLangLabelRes(lang: String?): Int =
    when (lang) {
        "zh" -> R.string.v4_019p_lang_zh
        "en" -> R.string.v4_019p_lang_en
        "es" -> R.string.v4_019p_lang_es
        else -> R.string.v4_019p_lang_auto
    }

// endregion

// region 媒体 / 文件 / 链接 / 语音分段（019 FR-021）

private val MediaTabs = listOf(RoomMediaKind.Media, RoomMediaKind.File, RoomMediaKind.Link, RoomMediaKind.Voice)

@Stable
private class RoomMediaSectionState(
    private val roomId: String,
    private val services: RoomProfileServices,
    private val scope: CoroutineScope,
) {
    var kind by mutableStateOf(RoomMediaKind.Media)
    val lists = mutableStateMapOf<RoomMediaKind, RoomMediaListState>()
    val loading = mutableStateMapOf<RoomMediaKind, Boolean>()
    val failed = mutableStateMapOf<RoomMediaKind, Boolean>()

    fun ensureLoaded(target: RoomMediaKind) {
        if (lists[target]?.loaded == true || loading[target] == true) return
        load(target, firstPage = true)
    }

    fun loadMore() {
        val cursor = lists[kind]?.cursorForNextPage ?: return
        load(kind, firstPage = false, cursor = cursor)
    }

    fun retry() = load(kind, firstPage = lists[kind]?.loaded != true, cursor = lists[kind]?.cursorForNextPage)

    private fun load(target: RoomMediaKind, firstPage: Boolean, cursor: String? = null) {
        if (loading[target] == true) return
        loading[target] = true
        failed[target] = false
        scope.launch {
            runCatchingCancellable {
                val page = services.mediaRepository.page(roomId, target, if (firstPage) null else cursor)
                val local = if (!page.available) services.chatRepository.messages(roomId).first() else emptyList()
                (lists[target] ?: RoomMediaListState()).merge(page, firstPage) { local }
            }.onSuccess { lists[target] = it }
                .onFailure { if (it is CancellationException) throw it; failed[target] = true }
            loading[target] = false
        }
    }
}

/**
 * 资料页的分段区（原型 `.up-media`）：媒体网格（3 列方形缩略图，视频带时长）、文件列表（名称 / 大小 · 时间）、
 * 链接列表（预览标题 + 网址）、语音列表；倒序分页，“加载更多”取下一页。E2EE / relay_only 时只显示本设备已下载的内容并提示。
 */
@Composable
fun V4RoomMediaSection(roomId: String, onMessage: (String) -> Unit, modifier: Modifier = Modifier) {
    val services = LocalRoomProfileServices.current ?: return
    val scope = rememberCoroutineScope()
    val state = remember(roomId, services) { RoomMediaSectionState(roomId, services, scope) }
    var preview by remember(roomId) { mutableStateOf<RoomMediaItem?>(null) }
    val context = LocalContext.current
    val colors = V4Theme.colors
    LaunchedEffect(state, state.kind) { state.ensureLoaded(state.kind) }
    val openFailed = appString(R.string.v4_019p_open_failed)
    val downloading = appString(R.string.v4_019p_downloading)
    fun openItem(item: RoomMediaItem) {
        when (item.type) {
            RoomMediaItemType.Image, RoomMediaItemType.Video -> preview = item
            RoomMediaItemType.Link -> item.link?.url?.let { url -> if (!context.openUrl(url)) onMessage(openFailed) }
            else -> {
                val attachment = item.attachment ?: return
                onMessage(downloading)
                scope.launch {
                    runCatchingCancellable { services.chatRepository.downloadAndCacheAttachment(roomId, attachment) }
                        .onSuccess { cached ->
                            val path = cached.localPath?.takeIf { File(it).isFile }
                            if (path == null || !context.openLocalFile(path, cached.mime ?: attachment.mime)) onMessage(openFailed)
                        }
                        .onFailure { if (it is CancellationException) throw it; onMessage(openFailed) }
                }
            }
        }
    }
    V4Section(modifier = modifier.testTag("room-media-section")) {
        V4SegmentedControl(
            items =
                listOf(
                    V4SegmentItem(appString(R.string.v4_019p_tab_media)),
                    V4SegmentItem(appString(R.string.v4_019p_tab_files)),
                    V4SegmentItem(appString(R.string.v4_019p_tab_links)),
                    V4SegmentItem(appString(R.string.v4_019p_tab_voice)),
                ),
            selectedIndex = MediaTabs.indexOf(state.kind),
            onSelect = { index -> state.kind = MediaTabs[index] },
            modifier = Modifier.padding(10.dp).testTag("room-media-tabs"),
        )
        val list = state.lists[state.kind]
        val isLoading = state.loading[state.kind] == true
        if (list?.localOnly == true) {
            Row(
                Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 4.dp).testTag("room-media-local-note"),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                V4Icon(R.drawable.v4_ic_info, contentDescription = null, size = 14.dp, tint = colors.textSecondary)
                Text(appString(R.string.v4_019p_local_only_note), style = V4Theme.typography.xs, color = colors.textSecondary)
            }
        }
        when {
            list == null && isLoading -> Box(Modifier.fillMaxWidth().padding(24.dp), contentAlignment = Alignment.Center) { V4Spinner(size = 20.dp) }
            list == null && state.failed[state.kind] == true -> RoomMediaRetry(state::retry)
            list == null -> Spacer(Modifier.heightIn(min = 60.dp))
            list.items.isEmpty() -> RoomMediaEmpty(state.kind)
            else -> {
                when (state.kind) {
                    RoomMediaKind.Media -> RoomMediaGrid(roomId, list.items, services, onOpen = ::openItem)
                    else -> list.items.forEachIndexed { index, item -> RoomMediaRow(item, divider = index > 0, onClick = { openItem(item) }) }
                }
                when {
                    isLoading -> Box(Modifier.fillMaxWidth().padding(12.dp), contentAlignment = Alignment.Center) { V4Spinner(size = 18.dp) }
                    state.failed[state.kind] == true -> RoomMediaRetry(state::retry)
                    list.cursorForNextPage != null ->
                        V4ListRow(
                            appString(R.string.v4_019p_load_more),
                            divider = true,
                            tone = com.redcode.im.androidapp.ui.v4.V4RowTone.Accent,
                            onClick = state::loadMore,
                            modifier = Modifier.testTag("room-media-load-more"),
                        )
                }
            }
        }
    }
    preview?.let { item -> RoomMediaPreviewDialog(roomId, item, services, onDismiss = { preview = null }) }
}

@Composable
private fun RoomMediaRetry(onRetry: () -> Unit) {
    val colors = V4Theme.colors
    Row(
        Modifier.fillMaxWidth().padding(16.dp).testTag("room-media-error"),
        horizontalArrangement = Arrangement.Center,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(appString(R.string.load_failed), style = V4Theme.typography.sm, color = colors.danger)
        Text(
            appString(R.string.retry),
            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
            color = colors.accent,
            modifier = Modifier.padding(start = 12.dp).clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onRetry).testTag("room-media-retry"),
        )
    }
}

@Composable
private fun RoomMediaEmpty(kind: RoomMediaKind) {
    val colors = V4Theme.colors
    val (icon, text) =
        when (kind) {
            RoomMediaKind.Media -> R.drawable.v4_ic_image to R.string.v4_019p_empty_media
            RoomMediaKind.File -> R.drawable.v4_ic_file to R.string.v4_019p_empty_files
            RoomMediaKind.Link -> R.drawable.v4_ic_link to R.string.v4_019p_empty_links
            RoomMediaKind.Voice -> R.drawable.v4_ic_mic to R.string.v4_019p_empty_voice
        }
    Column(
        Modifier.fillMaxWidth().padding(vertical = 22.dp).testTag("room-media-empty"),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        V4Icon(icon, contentDescription = null, size = 26.dp, tint = colors.textTertiary)
        Text(appString(text), style = V4Theme.typography.sm, color = colors.textSecondary)
    }
}

@Composable
private fun RoomMediaGrid(roomId: String, items: List<RoomMediaItem>, services: RoomProfileServices, onOpen: (RoomMediaItem) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(start = 10.dp, end = 10.dp, bottom = 10.dp), verticalArrangement = Arrangement.spacedBy(3.dp)) {
        items.chunked(3).forEach { row ->
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(3.dp)) {
                row.forEach { item -> RoomMediaTile(roomId, item, services, Modifier.weight(1f), onClick = { onOpen(item) }) }
                repeat(3 - row.size) { Spacer(Modifier.weight(1f)) }
            }
        }
    }
}

@Composable
private fun RoomMediaTile(roomId: String, item: RoomMediaItem, services: RoomProfileServices, modifier: Modifier, onClick: () -> Unit) {
    val colors = V4Theme.colors
    val attachment = item.attachment
    val path = rememberRoomMediaThumbnailPath(roomId, item, services)
    val bitmap = rememberAttachmentImage(path, maxDimension = 360)
    Box(
        modifier
            .aspectRatio(1f)
            .clip(RoundedCornerShape(6.dp))
            .background(colors.controlTrack)
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick)
            .testTag("room-media-tile-${item.messageId}-${item.position}"),
        contentAlignment = Alignment.Center,
    ) {
        if (bitmap != null) {
            Image(bitmap, contentDescription = attachment?.name, contentScale = ContentScale.Crop, modifier = Modifier.fillMaxSize())
        } else {
            V4Icon(if (item.type == RoomMediaItemType.Video) R.drawable.v4_ic_video else R.drawable.v4_ic_image, contentDescription = null, size = 22.dp, tint = colors.textTertiary)
        }
        if (item.type == RoomMediaItemType.Video) {
            Row(
                Modifier
                    .align(Alignment.BottomStart)
                    .padding(4.dp)
                    .background(Color.Black.copy(alpha = 0.55f), RoundedCornerShape(8.dp))
                    .padding(horizontal = 5.dp, vertical = 1.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(2.dp),
            ) {
                V4Icon(R.drawable.v4_ic_play, contentDescription = null, size = 10.dp, tint = Color.White)
                attachment?.durationMs?.let { Text(formatDuration(it), style = V4Theme.typography.xs, color = Color.White) }
            }
        }
    }
}

/**
 * 缩略图本地路径：先用本地已有文件；否则优先下载服务端缩略图（明文模式），失败时图片退回原图（≤8MB），视频只显示占位图标。
 */
@Composable
private fun rememberRoomMediaThumbnailPath(roomId: String, item: RoomMediaItem, services: RoomProfileServices): String? {
    val attachment = item.attachment ?: return null
    var path by remember(attachment.key) {
        mutableStateOf(listOfNotNull(attachment.thumbnailLocalPath, attachment.localPath.takeIf { item.type == RoomMediaItemType.Image }).firstOrNull { File(it).isFile })
    }
    LaunchedEffect(attachment.key) {
        if (path != null) return@LaunchedEffect
        val thumbKey = attachment.thumbnailKey
        val fromThumb =
            thumbKey?.let { key ->
                runCatchingCancellable {
                    services.chatRepository.downloadAndCacheAttachment(roomId, MessageAttachment(key = key, thumbnailKey = key, mime = "image/jpeg")).localPath
                }.onFailure { if (it is CancellationException) throw it }.getOrNull()
            }
        path =
            fromThumb ?: if (item.type == RoomMediaItemType.Image && (attachment.size ?: 0L) <= 8L * 1024 * 1024) {
                runCatchingCancellable { services.chatRepository.downloadAndCacheAttachment(roomId, attachment).localPath }
                    .onFailure { if (it is CancellationException) throw it }
                    .getOrNull()
            } else {
                null
            }
    }
    return path
}

@Composable
private fun RoomMediaRow(item: RoomMediaItem, divider: Boolean, onClick: () -> Unit) {
    val colors = V4Theme.colors
    val time = item.createdAt?.let { DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM).withZone(ZoneId.systemDefault()).format(it) }.orEmpty()
    val (badge, title, subtitle) =
        when (item.type) {
            RoomMediaItemType.Link -> {
                val link = item.link
                Triple(
                    (link?.siteName ?: link?.url?.let(::linkHost))?.firstOrNull()?.uppercase() ?: "#",
                    link?.title ?: link?.url.orEmpty(),
                    listOfNotNull(link?.url?.takeIf { link.title != null }, time.takeIf { link?.title == null }).joinToString(" · "),
                )
            }
            RoomMediaItemType.Audio ->
                Triple("", appString(R.string.v4_019p_voice_message), listOfNotNull(item.attachment?.durationMs?.let(::formatDuration), time).joinToString(" · "))
            else -> {
                val attachment = item.attachment
                val name = attachment?.displayName.orEmpty()
                Triple(
                    name.substringAfterLast('.', "").take(4).uppercase().ifEmpty { "FILE" },
                    name,
                    listOfNotNull(attachment?.size?.let(::formatFileSize), time).joinToString(" · "),
                )
            }
        }
    V4ListRow(
        title,
        subtitle = subtitle.takeIf { it.isNotEmpty() },
        divider = divider,
        leading = {
            Box(
                Modifier.size(40.dp).background(if (item.type == RoomMediaItemType.Audio) colors.accentSoft else colors.accent.copy(alpha = 0.12f), if (item.type == RoomMediaItemType.Audio) CircleShape else RoundedCornerShape(8.dp)),
                contentAlignment = Alignment.Center,
            ) {
                if (item.type == RoomMediaItemType.Audio) {
                    V4Icon(R.drawable.v4_ic_play, contentDescription = null, size = 18.dp, tint = colors.accent)
                } else {
                    Text(badge, style = V4Theme.typography.xs.copy(fontWeight = FontWeight.Bold), color = colors.accent, maxLines = 1, textAlign = TextAlign.Center)
                }
            }
        },
        onClick = onClick,
        modifier = Modifier.testTag("room-media-row-${item.messageId}-${item.position}"),
    )
}

/** 全屏预览（单张）：下载原图 / 视频后复用聊天预览页的图片缩放与视频播放。 */
@Composable
private fun RoomMediaPreviewDialog(roomId: String, item: RoomMediaItem, services: RoomProfileServices, onDismiss: () -> Unit) {
    val attachment = item.attachment ?: return onDismiss()
    var path by remember(attachment.key) { mutableStateOf(attachment.localPath?.takeIf { File(it).isFile }) }
    var failed by remember(attachment.key) { mutableStateOf(false) }
    LaunchedEffect(attachment.key) {
        if (path != null) return@LaunchedEffect
        runCatchingCancellable { services.chatRepository.downloadAndCacheAttachment(roomId, attachment).localPath }
            .onSuccess { path = it?.takeIf { p -> File(p).isFile }; failed = path == null }
            .onFailure { if (it is CancellationException) throw it; failed = true }
    }
    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false),
    ) {
        val dialogView = androidx.compose.ui.platform.LocalView.current
        SideEffect {
            val window = (dialogView.parent as? androidx.compose.ui.window.DialogWindowProvider)?.window
            if (window != null) {
                androidx.core.view.WindowCompat.getInsetsController(window, dialogView).apply {
                    isAppearanceLightStatusBars = false
                    isAppearanceLightNavigationBars = false
                }
            }
        }
        Box(Modifier.fillMaxSize().background(Color.Black).testTag("room-media-preview"), contentAlignment = Alignment.Center) {
            val current = path
            when {
                current != null && item.type == RoomMediaItemType.Video -> VideoPreviewPage(current, attachment)
                current != null -> ImagePreviewPage(current, attachment, onClose = onDismiss)
                failed -> Text(appString(R.string.v4_019p_open_failed), color = Color.White, style = V4Theme.typography.md)
                else -> V4Spinner(size = 36.dp)
            }
            Box(
                Modifier
                    .align(Alignment.TopStart)
                    .statusBarsPadding()
                    .padding(12.dp)
                    .size(40.dp)
                    .background(Color.Black.copy(alpha = 0.45f), CircleShape)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onDismiss)
                    .testTag("room-media-preview-close"),
                contentAlignment = Alignment.Center,
            ) {
                V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.close_preview), size = 18.dp, tint = Color.White)
            }
        }
    }
}

private fun formatDuration(durationMs: Int): String {
    val total = durationMs.coerceAtLeast(0) / 1000
    return "%d:%02d".format(total / 60, total % 60)
}

private fun linkHost(url: String): String? = runCatching { Uri.parse(url).host?.removePrefix("www.") }.getOrNull()

private fun Context.openUrl(url: String): Boolean =
    runCatching {
        startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        true
    }.getOrDefault(false)

private fun Context.openLocalFile(localPath: String, mime: String?): Boolean =
    runCatching {
        val file = File(localPath)
        val uri = FileProvider.getUriForFile(this, "$packageName.fileprovider", file)
        startActivity(
            Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mime?.takeIf { it.isNotBlank() } ?: guessMimeFromName(file.name))
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
            },
        )
        true
    }.getOrDefault(false)

/** 私聊 / 群聊是否显示资料页扩展（收藏夹等特殊会话不显示）。 */
fun ChatSummary.supportsRoomProfileExtras(): Boolean = roomType == ChatRoomType.Direct || roomType == ChatRoomType.Group

// endregion
