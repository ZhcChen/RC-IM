package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.core.coroutines.runCatchingCancellable
import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.config.AppEdition
import com.redcode.im.androidapp.core.config.AppFeatureFlags
import com.redcode.im.androidapp.core.model.ChatFolder
import com.redcode.im.androidapp.data.chat.ChatFolderDraft
import com.redcode.im.androidapp.data.chat.ChatFolderManagementRepository
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.isMissingRoute
import com.redcode.im.androidapp.data.usersettings.PrivacyExceptionRule
import com.redcode.im.androidapp.data.usersettings.UserSettings
import com.redcode.im.androidapp.data.usersettings.UserSettingsJson
import com.redcode.im.androidapp.data.usersettings.UserSettingsPatch
import com.redcode.im.androidapp.data.usersettings.UserSettingsRepository
import com.redcode.im.androidapp.data.usersettings.UserSettingsUpdateEvent
import com.redcode.im.androidapp.data.usersettings.V4FriendRequestPolicy
import com.redcode.im.androidapp.data.usersettings.V4PrivacyAudience
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.localizeServerError
import com.redcode.im.androidapp.ui.v4.V4FontScale
import com.redcode.im.androidapp.ui.v4.V4IconTint
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.serialization.json.JsonObject

// v4 设置与我的（011 T030 Android）的纯逻辑与控制器，口径与 iOS `V4SettingsModels.swift` 一致：
// 首页入口可见性（版本形态、服务端能力）、用户级服务端设置的读取 / 乐观更新 / 失败只回滚本次字段 / WS 按 updated_at 合并、
// 会话分组的编辑校验与增删改排序、外观选项。视图只负责显示。

// region 服务端能力

/** 服务端是否有 v4 用户设置接口：未知（未探测或探测失败）、有、没有（v3 服务端）。 */
enum class V4ServerSettingsSupport { Unknown, Supported, Unsupported }

/**
 * v3 等旧服务端没有该接口：404 / 405 / 无业务码 403（与会话分组同口径，见 [isMissingRoute]）；
 * 另外 v3 把 `/users/me/settings` 交给 `/users/{id}` 时会因 id 不是 uuid 得到无业务码的 400，同样视为不支持。
 */
fun Throwable.isV4SettingsEndpointMissing(): Boolean =
    this is NetworkFailure && (isMissingRoute() || (statusCode == 400 && code == null))

// endregion

// region 设置首页入口

enum class V4SettingsEntry(
    val key: String,
    @param:StringRes val titleRes: Int,
    @param:DrawableRes val iconRes: Int,
    val tint: V4IconTint,
) {
    Favorites("favorites", R.string.my_favorites, R.drawable.v4_ic_star, V4IconTint.Purple),
    Devices("devices", R.string.login_devices, R.drawable.v4_ic_devices, V4IconTint.Orange),
    Notifications("notifications", R.string.v4_settings_notifications, R.drawable.v4_ic_bell, V4IconTint.Red),

    /** 011 T050：聊天设置（回车发送、发图压缩等）。 */
    Chat("chat", R.string.v4_t050_chat_settings, R.drawable.v4_ic_chats, V4IconTint.Blue),
    Privacy("privacy", R.string.v4_settings_privacy, R.drawable.v4_ic_lock, V4IconTint.Gray),
    Data("data", R.string.v4_settings_data, R.drawable.v4_ic_data, V4IconTint.Green),
    Appearance("appearance", R.string.v4_settings_appearance, R.drawable.v4_ic_palette, V4IconTint.Teal),
    Folders("folders", R.string.v4_settings_folders, R.drawable.v4_ic_folder, V4IconTint.Indigo),
    Language("language", R.string.language, R.drawable.v4_ic_globe, V4IconTint.Purple),

    /** 019 FR-030：自动翻译（账号级，按权益显示）。 */
    AutoTranslate("translate", R.string.v4_019s_translate_title, R.drawable.v4_ic_translate, V4IconTint.Blue),
    Stickers("stickers", R.string.my_stickers, R.drawable.v4_ic_sticker, V4IconTint.Orange),

    /** 023 FR-009：我的订阅（当前套餐与兑换码）。 */
    Subscription("subscription", R.string.v4_023r_title, R.drawable.v4_ic_crown, V4IconTint.Indigo),
    AccountSecurity("account", R.string.account_security, R.drawable.v4_ic_shield, V4IconTint.Yellow),
    Feedback("feedback", R.string.feedback, R.drawable.v4_ic_help, V4IconTint.Orange),
    NetworkDiagnostics("network-diagnostics", R.string.network_diagnostics, R.drawable.v4_ic_wifi, V4IconTint.Teal),
    About("version", R.string.v4_settings_about, R.drawable.v4_ic_info, V4IconTint.Teal),
    ;

    /** 沿用 v3 的 `settings-<名称>` 测试标签（`settings-account`、`settings-language`、`settings-version`…）。 */
    val testTag: String get() = "settings-$key"

    companion object {
        /** 原型分组：收藏 / 设备 / 我的订阅（023，原型暂无；与 iOS 一致放首组）；通知 … 语言 / 贴纸；账号与安全；帮助 / 诊断 / 关于。 */
        val sections: List<List<V4SettingsEntry>> =
            listOf(
                listOf(Favorites, Devices, Subscription),
                listOf(Notifications, Privacy, Data, Chat, Appearance, Folders, Language, AutoTranslate, Stickers),
                listOf(AccountSecurity),
                listOf(Feedback, NetworkDiagnostics, About),
            )

        /**
         * 当前可见的入口：语言只在正常版显示（西语固定版隐藏）；聊天分组只在 v4 服务端（分组接口可用）显示；
         * 自动翻译只在账号权益允许且服务端设置可用时显示（019 FR-030）。空分组整组去掉。
         */
        fun visibleSections(
            edition: AppEdition,
            foldersSupported: Boolean?,
            autoTranslateVisible: Boolean = false,
        ): List<List<V4SettingsEntry>> =
            sections
                .map { section ->
                    section.filter { entry ->
                        when (entry) {
                            Language -> AppFeatureFlags.languageSwitcherVisible(edition)
                            Folders -> foldersSupported == true
                            AutoTranslate -> autoTranslateVisible
                            else -> true
                        }
                    }
                }.filter { it.isNotEmpty() }
    }
}

@StringRes
fun V4PrivacyAudience.labelRes(): Int =
    when (this) {
        V4PrivacyAudience.Everyone -> R.string.v4_privacy_everyone
        V4PrivacyAudience.Contacts -> R.string.v4_privacy_contacts
        V4PrivacyAudience.Nobody -> R.string.v4_privacy_nobody
    }

@StringRes
fun V4FriendRequestPolicy.labelRes(): Int =
    when (this) {
        V4FriendRequestPolicy.Everyone -> R.string.v4_privacy_everyone
        V4FriendRequestPolicy.FriendsOfFriends -> R.string.v4_privacy_friends_of_friends
        V4FriendRequestPolicy.Nobody -> R.string.v4_privacy_nobody
    }

/** 隐私页三个选项菜单（标题 + 选项 + 当前值 + 生成的补丁）。 */
enum class V4PrivacyPicker(@param:StringRes val titleRes: Int, @param:StringRes val rowRes: Int) {
    Phone(R.string.v4_privacy_phone_title, R.string.v4_privacy_phone),
    LastSeen(R.string.v4_privacy_last_seen_title, R.string.v4_privacy_last_seen),
    FriendRequests(R.string.v4_privacy_friend_requests_title, R.string.v4_privacy_friend_requests),

    /** 019 FR-034：谁可以拉我进群。 */
    GroupInvite(R.string.v4_019s_group_invite_title, R.string.v4_019s_group_invite_row),
    ;

    /** 选项序号 0..2（与服务端取值相同）及文案。 */
    val optionLabels: List<Int>
        get() =
            when (this) {
                Phone, LastSeen, GroupInvite -> V4PrivacyAudience.entries.map { it.labelRes() }
                FriendRequests -> V4FriendRequestPolicy.entries.map { it.labelRes() }
            }

    fun selectedIndex(settings: UserSettings): Int =
        when (this) {
            Phone -> settings.phoneVisibility.wire
            LastSeen -> settings.lastSeenVisibility.wire
            FriendRequests -> settings.friendRequestPolicy.wire
            GroupInvite -> settings.groupInvitePolicy.wire
        }

    fun patch(index: Int): UserSettingsPatch =
        when (this) {
            Phone -> UserSettingsPatch(phoneVisibility = V4PrivacyAudience.fromWire(index, V4PrivacyAudience.Contacts))
            LastSeen -> UserSettingsPatch(lastSeenVisibility = V4PrivacyAudience.fromWire(index, V4PrivacyAudience.Everyone))
            FriendRequests -> UserSettingsPatch(friendRequestPolicy = V4FriendRequestPolicy.fromWire(index))
            GroupInvite -> UserSettingsPatch(groupInvitePolicy = V4PrivacyAudience.fromWire(index, V4PrivacyAudience.Everyone))
        }

    /** 对应的例外名单规则（手机号可见 1、拉我进群 3）；最后在线、加好友方式没有例外。 */
    val exceptionRule: PrivacyExceptionRule?
        get() =
            when (this) {
                Phone -> PrivacyExceptionRule.PhoneVisibility
                GroupInvite -> PrivacyExceptionRule.GroupInvite
                LastSeen, FriendRequests -> null
            }
}

// endregion

// region 用户级服务端设置控制器

/** 一次性提示（界面显示后调用 [V4UserSettingsController.clearNotice]）。 */
sealed interface V4SettingsNotice {
    data object SaveFailed : V4SettingsNotice

    data object ResetDone : V4SettingsNotice

    data class ResetFailed(val message: String) : V4SettingsNotice
}

fun V4SettingsNotice.text(): String =
    when (this) {
        V4SettingsNotice.SaveFailed -> AppText.string(R.string.v4_settings_save_failed)
        V4SettingsNotice.ResetDone -> AppText.string(R.string.v4_notifications_reset_done)
        is V4SettingsNotice.ResetFailed -> message
    }

data class V4UserSettingsState(
    val settings: UserSettings? = null,
    val support: V4ServerSettingsSupport = V4ServerSettingsSupport.Unknown,
    val isLoading: Boolean = false,
    val isResetting: Boolean = false,
    val notice: V4SettingsNotice? = null,
) {
    /** 服务端设置项是否显示：读取成功且服务端支持。 */
    val showsServerSettings: Boolean get() = support == V4ServerSettingsSupport.Supported && settings != null

    /** 发送链接预览（服务端 `link_preview_enabled`）；未读到时按默认开启。 */
    val sendsLinkPreviews: Boolean get() = settings?.linkPreviewEnabled ?: true
}

/**
 * 隐私 / 通知 / 已读 / 发送链接预览等服务端设置（FR-024～026）：
 * - [load]：读取；v3 服务端（接口不存在）记为不支持，界面隐藏服务端项，本机项照常；断网保留已知值。
 * - [update]：乐观更新，请求失败时只把本次改动、且当前仍是乐观值的字段改回原值（期间被其它端覆盖的不动），给出提示。
 * - [applyEvent]：WS `user_settings_update` 与接口返回都按 `updated_at` 合并，新者胜。
 * - [resetNotifications]：恢复通知默认值与各会话通知设置，随后通知会话列表刷新。
 *
 * 不持有协程作用域：调用方（页面 / 外壳）负责启动挂起调用，便于单测。
 */
class V4UserSettingsController(
    private val repository: UserSettingsRepository?,
    /** 本机重置通知成功后刷新会话列表（静音状态由服务端恢复）。 */
    private val onRoomNotificationsReset: suspend () -> Unit = {},
) {
    private val mutableState =
        MutableStateFlow(V4UserSettingsState(support = if (repository == null) V4ServerSettingsSupport.Unsupported else V4ServerSettingsSupport.Unknown))
    val state: StateFlow<V4UserSettingsState> = mutableState.asStateFlow()

    fun clearNotice() = mutableState.update { it.copy(notice = null) }

    suspend fun load() {
        val repository = repository ?: return
        mutableState.update { it.copy(isLoading = true) }
        try {
            val remote = repository.fetch()
            mutableState.update { it.copy(support = V4ServerSettingsSupport.Supported, settings = merged(it.settings, remote), isLoading = false) }
        } catch (error: Throwable) {
            if (error is kotlinx.coroutines.CancellationException) {
                mutableState.update { it.copy(isLoading = false) }
                throw error
            }
            mutableState.update {
                if (error.isV4SettingsEndpointMissing()) {
                    it.copy(support = V4ServerSettingsSupport.Unsupported, settings = null, isLoading = false)
                } else {
                    // 断网、超时、服务端错误：保留上次结果，下次进入页面或重连时再试。
                    it.copy(isLoading = false)
                }
            }
        }
    }

    /** 部分更新（乐观）。返回是否保存成功；服务端项未读到（或不支持）时不发请求。 */
    suspend fun update(patch: UserSettingsPatch): Boolean {
        val repository = repository ?: return false
        val previous = mutableState.value.settings ?: return false
        if (patch.isEmpty || mutableState.value.support != V4ServerSettingsSupport.Supported) return false
        val optimistic = previous.applying(patch)
        mutableState.update { it.copy(settings = optimistic) }
        return try {
            val saved = repository.update(patch)
            mutableState.update { it.copy(settings = merged(it.settings, saved)) }
            true
        } catch (error: Throwable) {
            if (error is kotlinx.coroutines.CancellationException) throw error
            mutableState.update { state ->
                val current = state.settings
                state.copy(
                    settings = current?.let { rollback(it, optimistic, previous, patch) },
                    notice = V4SettingsNotice.SaveFailed,
                    support = if (error.isV4SettingsEndpointMissing()) V4ServerSettingsSupport.Unsupported else state.support,
                )
            }
            false
        }
    }

    suspend fun resetNotifications(): Boolean {
        val repository = repository ?: return false
        if (mutableState.value.isResetting) return false
        mutableState.update { it.copy(isResetting = true) }
        return try {
            val result = repository.resetNotifications()
            mutableState.update { it.copy(settings = result.settings, isResetting = false, notice = V4SettingsNotice.ResetDone) }
            runCatchingCancellable { onRoomNotificationsReset() }
            true
        } catch (error: Throwable) {
            if (error is kotlinx.coroutines.CancellationException) {
                mutableState.update { it.copy(isResetting = false) }
                throw error
            }
            val message = localizeServerError(error) ?: AppText.string(R.string.v4_settings_save_failed)
            mutableState.update { it.copy(isResetting = false, notice = V4SettingsNotice.ResetFailed(message)) }
            false
        }
    }

    /** WS `user_settings_update`（其它设备的修改，或本机请求的回推）。会话列表刷新由事件处理器负责。 */
    /**
     * 019 T045：缺字段不覆盖本地（以当前设置为底）。返回 true 表示事件没带 019 字段、无法判断，调用方应再 [load] 一次。
     */
    fun applyEvent(payload: JsonObject): Boolean {
        val event = UserSettingsJson.event(payload, current = mutableState.value.settings)
        apply(event)
        return event.needsRefresh && repository != null
    }

    fun apply(event: UserSettingsUpdateEvent) {
        mutableState.update { it.copy(support = V4ServerSettingsSupport.Supported, settings = merged(it.settings, event.settings)) }
    }

    /** 退出登录：清空本账号的设置。 */
    fun clear() {
        mutableState.value = V4UserSettingsState(support = if (repository == null) V4ServerSettingsSupport.Unsupported else V4ServerSettingsSupport.Unknown)
    }

    companion object {
        /**
         * 多端合并：`updated_at` 新者胜，相同取后到的（本机请求的返回与其回推一致）；
         * 对方没有时间（从未保存过的默认值）只在本地也没有时间时采用。
         */
        fun merged(current: UserSettings?, incoming: UserSettings): UserSettings {
            current ?: return incoming
            val old = current.updatedAt
            val new = incoming.updatedAt
            return when {
                old == null -> incoming
                new == null -> current
                !new.isBefore(old) -> incoming
                else -> current
            }
        }

        /** 保存失败的回滚：只把本次改动、且当前值仍是乐观值的字段改回原值。 */
        fun rollback(current: UserSettings, optimistic: UserSettings, previous: UserSettings, patch: UserSettingsPatch): UserSettings {
            var next = current
            fun <T> revert(touched: Boolean, get: (UserSettings) -> T, set: (UserSettings, T) -> UserSettings) {
                if (touched && get(current) == get(optimistic)) next = set(next, get(previous))
            }
            revert(patch.lastSeenVisibility != null, { it.lastSeenVisibility }) { s, v -> s.copy(lastSeenVisibility = v) }
            revert(patch.phoneVisibility != null, { it.phoneVisibility }) { s, v -> s.copy(phoneVisibility = v) }
            revert(patch.friendRequestPolicy != null, { it.friendRequestPolicy }) { s, v -> s.copy(friendRequestPolicy = v) }
            revert(patch.discoverableByPhone != null, { it.discoverableByPhone }) { s, v -> s.copy(discoverableByPhone = v) }
            revert(patch.readReceiptsEnabled != null, { it.readReceiptsEnabled }) { s, v -> s.copy(readReceiptsEnabled = v) }
            revert(patch.notifyPrivate != null, { it.notifyPrivate }) { s, v -> s.copy(notifyPrivate = v) }
            revert(patch.notifyGroup != null, { it.notifyGroup }) { s, v -> s.copy(notifyGroup = v) }
            revert(patch.notifyShowPreview != null, { it.notifyShowPreview }) { s, v -> s.copy(notifyShowPreview = v) }
            revert(patch.linkPreviewEnabled != null, { it.linkPreviewEnabled }) { s, v -> s.copy(linkPreviewEnabled = v) }
            revert(patch.groupInvitePolicy != null, { it.groupInvitePolicy }) { s, v -> s.copy(groupInvitePolicy = v) }
            revert(patch.translateReceiveAuto != null, { it.translateReceiveAuto }) { s, v -> s.copy(translateReceiveAuto = v) }
            revert(patch.translateKeepOriginal != null, { it.translateKeepOriginal }) { s, v -> s.copy(translateKeepOriginal = v) }
            revert(patch.touchesTranslateTargetLang, { it.translateTargetLang }) { s, v -> s.copy(translateTargetLang = v) }
            revert(patch.translateSkipLangs != null, { it.translateSkipLangs }) { s, v -> s.copy(translateSkipLangs = v) }
            return next
        }
    }
}

// endregion

// region 会话分组规则

/**
 * 分组编辑校验（与服务端 `services/chat_folders.rs` 一致）：名称去首尾空白后 1～24 个字符（按 Unicode 码点，
 * 与 Rust `chars().count()` 相同）；图标最多 16 个字符；指定 / 排除会话各最多 200 个；每人最多 20 个未删除分组。
 */
object V4ChatFolderRules {
    const val NAME_MAX_LENGTH = 24
    const val EMOJI_MAX_LENGTH = 16
    const val ROOMS_MAX_COUNT = 200

    sealed interface Issue {
        data object NameEmpty : Issue

        data object NameTooLong : Issue

        data object EmojiTooLong : Issue

        data object TooManyRooms : Issue

        data class LimitReached(val max: Int) : Issue
    }

    fun message(issue: Issue): String =
        when (issue) {
            Issue.NameEmpty -> AppText.string(R.string.v4_folder_error_name_empty)
            Issue.NameTooLong -> AppText.string(R.string.v4_folder_error_name_long, NAME_MAX_LENGTH)
            Issue.EmojiTooLong -> AppText.string(R.string.v4_folder_error_emoji_long)
            Issue.TooManyRooms -> AppText.string(R.string.v4_folder_error_rooms, ROOMS_MAX_COUNT)
            is Issue.LimitReached -> AppText.string(R.string.v4_folder_limit_reached, issue.max)
        }

    fun length(text: String): Int = text.codePointCount(0, text.length)

    fun validate(draft: ChatFolderDraft): Issue? {
        val name = draft.name.trim()
        if (name.isEmpty()) return Issue.NameEmpty
        if (length(name) > NAME_MAX_LENGTH) return Issue.NameTooLong
        val emoji = draft.emoji?.trim().orEmpty()
        if (length(emoji) > EMOJI_MAX_LENGTH) return Issue.EmojiTooLong
        if (draft.includeRoomIds.distinct().size > ROOMS_MAX_COUNT || draft.excludeRoomIds.distinct().size > ROOMS_MAX_COUNT) return Issue.TooManyRooms
        return null
    }

    fun canCreate(existing: Int, max: Int): Boolean = existing < max

    /** 没有任何包含条件：保存后服务端不含任何会话（客户端提示）。 */
    fun hasNoInclusion(draft: ChatFolderDraft): Boolean = draft.includeTypes == 0 && draft.includeRoomIds.isEmpty()

    data class Option(val bit: Int, @param:StringRes val labelRes: Int, @param:DrawableRes val iconRes: Int)

    /** 包含类型（`include_types`）在编辑页的顺序。 */
    val includeOptions: List<Option> =
        listOf(
            Option(ChatFolder.INCLUDE_PRIVATE, R.string.v4_folder_type_private, R.drawable.v4_ic_user),
            Option(ChatFolder.INCLUDE_GROUP, R.string.v4_folder_type_groups, R.drawable.v4_ic_users),
            Option(ChatFolder.INCLUDE_UNREAD, R.string.v4_folder_type_unread, R.drawable.v4_ic_mark_unread_mobile),
            Option(ChatFolder.INCLUDE_CUSTOMER, R.string.v4_folder_type_customers, R.drawable.v4_ic_star),
            Option(ChatFolder.INCLUDE_MUTED, R.string.v4_folder_type_muted, R.drawable.v4_ic_mute),
        )

    /** 排除条件（`exclude_flags`）。 */
    val excludeOptions: List<Option> =
        listOf(
            Option(ChatFolder.EXCLUDE_MUTED, R.string.v4_folder_exclude_muted, R.drawable.v4_ic_mute),
            Option(ChatFolder.EXCLUDE_READ, R.string.v4_folder_exclude_read, R.drawable.v4_ic_checks),
            Option(ChatFolder.EXCLUDE_ARCHIVED, R.string.v4_folder_exclude_archived, R.drawable.v4_ic_archive),
        )

    fun toggle(flags: Int, bit: Int): Int = flags xor bit

    fun toggleRoom(ids: List<String>, roomId: String): List<String> = if (roomId in ids) ids - roomId else ids + roomId

    /** 分组行说明（原型 `folderDesc`）：类型 · N 个会话 · 排除…；都没有时“未设置条件”。 */
    fun summary(draft: ChatFolderDraft): String {
        val parts = mutableListOf<String>()
        val types = includeOptions.filter { draft.includeTypes and it.bit != 0 }.map { AppText.string(it.labelRes) }
        if (types.isNotEmpty()) parts += types.joinToString(", ")
        if (draft.includeRoomIds.isNotEmpty()) parts += AppText.plural(R.plurals.v4_t052_pl_chats, draft.includeRoomIds.size, draft.includeRoomIds.size)
        val excluded = excludeOptions.filter { draft.excludeFlags and it.bit != 0 }.map { AppText.string(it.labelRes) }.toMutableList()
        if (draft.excludeRoomIds.isNotEmpty()) excluded += AppText.plural(R.plurals.v4_t052_pl_chats, draft.excludeRoomIds.size, draft.excludeRoomIds.size)
        if (excluded.isNotEmpty()) parts += AppText.string(R.string.v4_folder_summary_exclude, excluded.joinToString(", "))
        return if (parts.isEmpty()) AppText.string(R.string.v4_folder_summary_none) else parts.joinToString(" · ")
    }

    /** 把 [from] 位置的元素移到 [to]（结果列表中的下标）。越界时原样返回。 */
    fun <T> moving(items: List<T>, from: Int, to: Int): List<T> {
        if (from !in items.indices || to !in items.indices || from == to) return items
        val result = items.toMutableList()
        val item = result.removeAt(from)
        result.add(to, item)
        return result
    }

    /** 拖动排序：按位移量（以行高为单位，过半即换位）计算目标下标。 */
    fun dragTarget(from: Int, offsetPx: Float, rowHeightPx: Float, count: Int): Int {
        if (count <= 0 || rowHeightPx <= 0f) return from
        val steps = kotlin.math.round(offsetPx / rowHeightPx).toInt()
        return (from + steps).coerceIn(0, count - 1)
    }
}

// endregion

// region 会话分组管理

/**
 * 设置页“聊天分组”的增删改与排序。分组数据仍是会话列表那一份（[ChatRepository.chatFolders]，含 WS 增量），
 * 这里只调用接口并把结果合并回去，保证会话列表顶部胶囊即时变化。
 */
class V4ChatFolderManager(
    private val repository: ChatFolderManagementRepository?,
    private val chatRepository: ChatRepository,
) {
    sealed interface Failure {
        data class Invalid(val issue: V4ChatFolderRules.Issue) : Failure

        /** 分组已在其它设备删除（404 `40401`）：已重新同步。 */
        data object NotFound : Failure

        /** 服务端没有分组接口（v3）。 */
        data object Unsupported : Failure

        data class Other(val message: String) : Failure
    }

    fun message(failure: Failure): String =
        when (failure) {
            is Failure.Invalid -> V4ChatFolderRules.message(failure.issue)
            Failure.NotFound -> AppText.string(R.string.v4_folder_error_gone)
            Failure.Unsupported -> AppText.string(R.string.v4_settings_server_unsupported)
            is Failure.Other -> failure.message
        }

    suspend fun create(draft: ChatFolderDraft, existing: Int, max: Int): Failure? {
        if (!V4ChatFolderRules.canCreate(existing, max)) return Failure.Invalid(V4ChatFolderRules.Issue.LimitReached(max))
        V4ChatFolderRules.validate(draft)?.let { return Failure.Invalid(it) }
        return perform(max) { api -> chatRepository.applyChatFolderChanges(listOf(api.create(draft))) }
    }

    suspend fun update(original: ChatFolder, draft: ChatFolderDraft, max: Int): Failure? {
        V4ChatFolderRules.validate(draft)?.let { return Failure.Invalid(it) }
        val clearEmoji = !original.emoji.isNullOrBlank() && draft.emoji.isNullOrBlank()
        return perform(max) { api -> chatRepository.applyChatFolderChanges(listOf(api.update(original.id, draft, clearEmoji))) }
    }

    suspend fun delete(folder: ChatFolder, current: List<ChatFolder>, max: Int): Failure? =
        perform(max) { api ->
            val deleted = api.delete(folder.id)
            // 返回带 `deleted_at` 的记录；个别情况下没带时也按已删除处理。
            if (deleted.isDeleted) chatRepository.applyChatFolderChanges(listOf(deleted)) else chatRepository.replaceChatFolders(current.filter { it.id != folder.id })
        }

    /** 排序（乐观）：先按新顺序改写位置并刷新会话列表，失败时恢复原顺序。 */
    suspend fun reorder(original: List<ChatFolder>, orderedIds: List<String>, max: Int): Failure? {
        if (orderedIds == original.map { it.id }) return null
        val byId = original.associateBy { it.id }
        chatRepository.replaceChatFolders(orderedIds.mapIndexedNotNull { index, id -> byId[id]?.copy(position = index) })
        val failure =
            perform(max) { api ->
                val saved = api.reorder(orderedIds)
                if (saved.isNotEmpty()) chatRepository.replaceChatFolders(saved)
            }
        if (failure != null && failure != Failure.NotFound) chatRepository.replaceChatFolders(original)
        return failure
    }

    private suspend fun perform(max: Int, body: suspend (ChatFolderManagementRepository) -> Unit): Failure? {
        val api = repository ?: return Failure.Unsupported
        return try {
            body(api)
            null
        } catch (error: Throwable) {
            if (error is kotlinx.coroutines.CancellationException) throw error
            val failure = error as? NetworkFailure
            when {
                failure?.statusCode == 422 && failure.code == 50001 -> Failure.Invalid(V4ChatFolderRules.Issue.LimitReached(max))
                failure?.statusCode == 404 && failure.code != null -> {
                    runCatchingCancellable { chatRepository.refreshChatFolders() }
                    Failure.NotFound
                }
                failure != null && failure.isMissingRoute() -> Failure.Unsupported
                else -> Failure.Other(localizeServerError(error) ?: AppText.string(R.string.v4_settings_save_failed))
            }
        }
    }
}

// endregion

// region 外观

/**
 * 聊天背景（原型 `WALLS`）：经典纹样 + 4 种头像渐变 + 纯色，只存本机（v4 外观偏好 `v4_chat_wallpaper`）。
 * [avatarGradient] 为 `V4Tokens.AvatarGradients` 下标（原型 `--av-6/5/2/3`）。
 */
enum class V4ChatWallpaperOption(val persistedId: String, @param:StringRes val labelRes: Int, val avatarGradient: Int?) {
    Classic("classic", R.string.v4_wallpaper_classic, null),
    Sky("sky", R.string.v4_wallpaper_sky, 5),
    Mint("mint", R.string.v4_wallpaper_mint, 4),
    Peach("peach", R.string.v4_wallpaper_peach, 1),
    Violet("violet", R.string.v4_wallpaper_violet, 2),
    Plain("plain", R.string.v4_wallpaper_plain, null),
    ;

    companion object {
        val Default = Classic

        fun fromPersisted(raw: String?): V4ChatWallpaperOption = entries.firstOrNull { it.persistedId == raw } ?: Default
    }
}

/** 外观页字号滑杆：档位序号 0..3 与 [V4FontScale] 互转。 */
object V4FontSlider {
    fun index(scale: V4FontScale): Int = V4FontScale.entries.indexOf(scale)

    fun scale(value: Float): V4FontScale {
        val index = kotlin.math.round(value).toInt().coerceIn(0, V4FontScale.entries.lastIndex)
        return V4FontScale.entries[index]
    }
}

// endregion

// region 我的

/** “我的”页账号信息：项目的账号即手机号（纯数字 6～15 位）时显示 `+<数字>`；服务端另给 `phone` 时优先。 */
object V4MineInfo {
    fun phone(account: String, serverPhone: String? = null): String? {
        serverPhone?.trim()?.takeIf { it.isNotEmpty() }?.let { return if (it.startsWith("+")) it else "+$it" }
        val trimmed = account.trim()
        if (trimmed.length !in 6..15 || !trimmed.all { it in '0'..'9' }) return null
        return "+$trimmed"
    }

    /** 用户名行：`@账号`；空账号不显示。 */
    fun handle(account: String): String? = account.trim().takeIf { it.isNotEmpty() }?.let { "@$it" }
}

// endregion
