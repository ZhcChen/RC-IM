package com.redcode.im.androidapp.data.usersettings

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.NetworkFailure
import java.time.Instant
import java.time.OffsetDateTime
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonNull
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.contentOrNull
import kotlinx.serialization.json.intOrNull

// 用户级服务端设置（011 FR-024～026，`GET/PATCH /users/me/settings`）。字段与默认值见
// `specs/011-client-v4/data-model.md` 的 `user_settings`；路由与其它 `/users/me/*` 一样不带 `/api` 前缀。

/** 可见范围（最后在线、手机号）：0 所有人、1 联系人、2 没有人。 */
enum class V4PrivacyAudience(val wire: Int) {
    Everyone(0),
    Contacts(1),
    Nobody(2),
    ;

    companion object {
        fun fromWire(value: Int?, fallback: V4PrivacyAudience): V4PrivacyAudience = entries.firstOrNull { it.wire == value } ?: fallback
    }
}

/** 加我为好友的方式：0 所有人、1 好友的好友、2 没有人（服务端契约，与原型“需要验证 / 直接添加”不同）。 */
enum class V4FriendRequestPolicy(val wire: Int) {
    Everyone(0),
    FriendsOfFriends(1),
    Nobody(2),
    ;

    companion object {
        fun fromWire(value: Int?): V4FriendRequestPolicy = entries.firstOrNull { it.wire == value } ?: Everyone
    }
}

data class UserSettings(
    val lastSeenVisibility: V4PrivacyAudience = V4PrivacyAudience.Everyone,
    val phoneVisibility: V4PrivacyAudience = V4PrivacyAudience.Contacts,
    val friendRequestPolicy: V4FriendRequestPolicy = V4FriendRequestPolicy.Everyone,
    val discoverableByPhone: Boolean = true,
    val readReceiptsEnabled: Boolean = true,
    val notifyPrivate: Boolean = true,
    val notifyGroup: Boolean = true,
    val notifyShowPreview: Boolean = true,
    val linkPreviewEnabled: Boolean = true,
    /** 019 FR-034：谁可以拉我进群（0 所有人 / 1 我的联系人 / 2 没有人）。 */
    val groupInvitePolicy: V4PrivacyAudience = V4PrivacyAudience.Everyone,
    /** 019 FR-030：接收消息自动翻译。 */
    val translateReceiveAuto: Boolean = true,
    /** 019 FR-030：发出翻译时保留原文。 */
    val translateKeepOriginal: Boolean = true,
    /** 019 FR-030：翻译为（规范码 zh / en / es）；null 表示跟随界面语言。 */
    val translateTargetLang: String? = null,
    /** 019 FR-030：不翻译的语言（规范码，去重，最多 [TranslateLanguages.SKIP_MAX] 个）。 */
    val translateSkipLangs: List<String> = emptyList(),
    /** 缺行（从未保存过）时为 null；多端合并以它为准。 */
    val updatedAt: Instant? = null,
) {
    fun applying(patch: UserSettingsPatch): UserSettings =
        copy(
            lastSeenVisibility = patch.lastSeenVisibility ?: lastSeenVisibility,
            phoneVisibility = patch.phoneVisibility ?: phoneVisibility,
            friendRequestPolicy = patch.friendRequestPolicy ?: friendRequestPolicy,
            discoverableByPhone = patch.discoverableByPhone ?: discoverableByPhone,
            readReceiptsEnabled = patch.readReceiptsEnabled ?: readReceiptsEnabled,
            notifyPrivate = patch.notifyPrivate ?: notifyPrivate,
            notifyGroup = patch.notifyGroup ?: notifyGroup,
            notifyShowPreview = patch.notifyShowPreview ?: notifyShowPreview,
            linkPreviewEnabled = patch.linkPreviewEnabled ?: linkPreviewEnabled,
            groupInvitePolicy = patch.groupInvitePolicy ?: groupInvitePolicy,
            translateReceiveAuto = patch.translateReceiveAuto ?: translateReceiveAuto,
            translateKeepOriginal = patch.translateKeepOriginal ?: translateKeepOriginal,
            translateTargetLang = if (patch.clearsTranslateTargetLang) null else patch.translateTargetLang ?: translateTargetLang,
            translateSkipLangs = patch.translateSkipLangs ?: translateSkipLangs,
        )
}

/**
 * 翻译语言白名单（与服务端 `/translate`、`user_settings` 一致）：zh / en / es；
 * 兼容 `zh-CN`、`en-US`、`es-MX`、`es-419` 等写法（大小写不敏感），统一成规范码。
 */
object TranslateLanguages {
    val all: List<String> = listOf("zh", "en", "es")
    const val SKIP_MAX = 20

    fun normalize(raw: String?): String? {
        val value = raw?.trim()?.lowercase()?.replace('_', '-')?.takeIf { it.isNotEmpty() } ?: return null
        val primary = value.substringBefore('-')
        return primary.takeIf { it in all }
    }

    /** 不翻译的语言：规范化、去掉非白名单、去重，截到 [SKIP_MAX]。 */
    fun normalizeList(raw: List<String?>): List<String> = raw.mapNotNull(::normalize).distinct().take(SKIP_MAX)
}

/**
 * 部分更新：null 表示不修改；只编码改动的字段（服务端拒绝未知字段与 null）。
 * 例外：[clearsTranslateTargetLang] 为 true 时编码 `"translate_target_lang": null`（清除，恢复跟随界面语言）。
 */
data class UserSettingsPatch(
    val lastSeenVisibility: V4PrivacyAudience? = null,
    val phoneVisibility: V4PrivacyAudience? = null,
    val friendRequestPolicy: V4FriendRequestPolicy? = null,
    val discoverableByPhone: Boolean? = null,
    val readReceiptsEnabled: Boolean? = null,
    val notifyPrivate: Boolean? = null,
    val notifyGroup: Boolean? = null,
    val notifyShowPreview: Boolean? = null,
    val linkPreviewEnabled: Boolean? = null,
    val groupInvitePolicy: V4PrivacyAudience? = null,
    val translateReceiveAuto: Boolean? = null,
    val translateKeepOriginal: Boolean? = null,
    /** 新的翻译目标语言（规范码）；清除请用 [clearsTranslateTargetLang]。 */
    val translateTargetLang: String? = null,
    val clearsTranslateTargetLang: Boolean = false,
    val translateSkipLangs: List<String>? = null,
) {
    val isEmpty: Boolean get() = toJson().isEmpty()

    /** 本次补丁是否改了翻译目标语言（含清除）。 */
    val touchesTranslateTargetLang: Boolean get() = clearsTranslateTargetLang || translateTargetLang != null

    fun toJson(): JsonObject =
        JsonObject(
            buildMap {
                lastSeenVisibility?.let { put("last_seen_visibility", JsonPrimitive(it.wire)) }
                phoneVisibility?.let { put("phone_visibility", JsonPrimitive(it.wire)) }
                friendRequestPolicy?.let { put("friend_request_policy", JsonPrimitive(it.wire)) }
                discoverableByPhone?.let { put("discoverable_by_phone", JsonPrimitive(it)) }
                readReceiptsEnabled?.let { put("read_receipts_enabled", JsonPrimitive(it)) }
                notifyPrivate?.let { put("notify_private", JsonPrimitive(it)) }
                notifyGroup?.let { put("notify_group", JsonPrimitive(it)) }
                notifyShowPreview?.let { put("notify_show_preview", JsonPrimitive(it)) }
                linkPreviewEnabled?.let { put("link_preview_enabled", JsonPrimitive(it)) }
                groupInvitePolicy?.let { put("group_invite_policy", JsonPrimitive(it.wire)) }
                translateReceiveAuto?.let { put("translate_receive_auto", JsonPrimitive(it)) }
                translateKeepOriginal?.let { put("translate_keep_original", JsonPrimitive(it)) }
                when {
                    clearsTranslateTargetLang -> put("translate_target_lang", JsonNull)
                    translateTargetLang != null -> put("translate_target_lang", JsonPrimitive(translateTargetLang))
                }
                translateSkipLangs?.let { langs -> put("translate_skip_langs", JsonArray(langs.map(::JsonPrimitive))) }
            },
        )
}

/** `POST /users/me/settings/notifications/reset` 的结果。 */
data class UserSettingsResetResult(val settings: UserSettings, val roomsReset: Int)

/** WS `user_settings_update`：平铺全部字段 + `room_notifications_reset`。 */
data class UserSettingsUpdateEvent(
    val settings: UserSettings,
    val roomNotificationsReset: Boolean,
    /** 019 T045：事件没带 019 字段（无法判断取值），本地沿用旧值，需要再 GET 一次以服务端为准。 */
    val needsRefresh: Boolean = false,
)

/** 宽松解码：字段缺失、类型不对或越界时按字段回落默认值（与 iOS `UserSettings` 解码口径一致）。 */
object UserSettingsJson {
    fun settings(element: JsonElement?): UserSettings {
        val obj = element as? JsonObject ?: return UserSettings()
        val defaults = UserSettings()
        return UserSettings(
            lastSeenVisibility = V4PrivacyAudience.fromWire(obj.int("last_seen_visibility"), defaults.lastSeenVisibility),
            phoneVisibility = V4PrivacyAudience.fromWire(obj.int("phone_visibility"), defaults.phoneVisibility),
            friendRequestPolicy = V4FriendRequestPolicy.fromWire(obj.int("friend_request_policy")),
            discoverableByPhone = obj.bool("discoverable_by_phone") ?: defaults.discoverableByPhone,
            readReceiptsEnabled = obj.bool("read_receipts_enabled") ?: defaults.readReceiptsEnabled,
            notifyPrivate = obj.bool("notify_private") ?: defaults.notifyPrivate,
            notifyGroup = obj.bool("notify_group") ?: defaults.notifyGroup,
            notifyShowPreview = obj.bool("notify_show_preview") ?: defaults.notifyShowPreview,
            linkPreviewEnabled = obj.bool("link_preview_enabled") ?: defaults.linkPreviewEnabled,
            groupInvitePolicy = V4PrivacyAudience.fromWire(obj.int("group_invite_policy"), defaults.groupInvitePolicy),
            translateReceiveAuto = obj.bool("translate_receive_auto") ?: defaults.translateReceiveAuto,
            translateKeepOriginal = obj.bool("translate_keep_original") ?: defaults.translateKeepOriginal,
            // 空串、null、非白名单都按“跟随界面语言”。
            translateTargetLang = TranslateLanguages.normalize(obj.primitive("translate_target_lang")?.contentOrNull),
            translateSkipLangs =
                (obj["translate_skip_langs"] as? JsonArray)
                    ?.map { (it as? JsonPrimitive)?.contentOrNull }
                    ?.let(TranslateLanguages::normalizeList)
                    ?: defaults.translateSkipLangs,
            updatedAt = obj.instant("updated_at"),
        )
    }

    fun reset(element: JsonElement?): UserSettingsResetResult =
        UserSettingsResetResult(settings(element), (element as? JsonObject)?.int("rooms_reset") ?: 0)

    /**
     * WS `user_settings_update`。019 T045：缺字段不覆盖本地（[current]），防止旧服务端（或 Protobuf 省略了默认值）
     * 把本地已开启的翻译设置、拉群策略改回 false / 0：
     * - 事件带 019 新字段的任一非默认值（或 JSON 里出现翻译开关键）时视为 019 服务端，缺失的 019 字段按 proto3 默认（false / 0 / 空）；
     * - 一个都没有时无法区分“旧服务端没发”与“新服务端全是默认值”，019 字段沿用本地，[UserSettingsUpdateEvent.needsRefresh]
     *   为 true，调用方再 GET 一次以服务端为准。
     * 011 字段（隐私 / 通知等）沿用原口径。
     */
    fun event(payload: JsonObject, current: UserSettings? = null): UserSettingsUpdateEvent {
        val parsed = settings(payload)
        val local = current ?: UserSettings()
        val receiveAuto = payload.bool("translate_receive_auto")
        val keepOriginal = payload.bool("translate_keep_original")
        val invitePolicy = payload.int("group_invite_policy")
        val skipLangs = (payload["translate_skip_langs"] as? JsonArray)?.takeIf { it.isNotEmpty() }
        val targetLang = TranslateLanguages.normalize(payload.primitive("translate_target_lang")?.contentOrNull)
        val looks019 = receiveAuto != null || keepOriginal != null || (invitePolicy != null && invitePolicy != 0) || skipLangs != null || targetLang != null
        val settings =
            if (looks019) {
                parsed.copy(
                    groupInvitePolicy = V4PrivacyAudience.fromWire(invitePolicy ?: 0, V4PrivacyAudience.Everyone),
                    translateReceiveAuto = receiveAuto ?: false,
                    translateKeepOriginal = keepOriginal ?: false,
                )
            } else {
                parsed.copy(
                    groupInvitePolicy = local.groupInvitePolicy,
                    translateReceiveAuto = local.translateReceiveAuto,
                    translateKeepOriginal = local.translateKeepOriginal,
                    translateTargetLang = local.translateTargetLang,
                    translateSkipLangs = local.translateSkipLangs,
                )
            }
        return UserSettingsUpdateEvent(settings, payload.bool("room_notifications_reset") ?: false, needsRefresh = !looks019)
    }

    private fun JsonObject.primitive(key: String): JsonPrimitive? = this[key] as? JsonPrimitive

    private fun JsonObject.int(key: String): Int? =
        primitive(key)?.let { it.intOrNull ?: it.contentOrNull?.trim()?.toIntOrNull() }

    private fun JsonObject.bool(key: String): Boolean? =
        primitive(key)?.let { it.booleanOrNull ?: it.contentOrNull?.trim()?.lowercase()?.toBooleanStrictOrNull() }

    private fun JsonObject.instant(key: String): Instant? {
        val raw = primitive(key)?.contentOrNull?.trim()?.takeIf { it.isNotEmpty() } ?: return null
        return runCatching { Instant.parse(raw) }.recoverCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull()
    }
}

object UserSettingsEndpoints {
    val settings: APIEndpoint get() = APIEndpoint(HTTPMethod.GET, "/users/me/settings")
    val update: APIEndpoint get() = APIEndpoint(HTTPMethod.PATCH, "/users/me/settings")
    val resetNotifications: APIEndpoint get() = APIEndpoint(HTTPMethod.POST, "/users/me/settings/notifications/reset")
}

interface UserSettingsRepository {
    suspend fun fetch(): UserSettings

    suspend fun update(patch: UserSettingsPatch): UserSettings

    suspend fun resetNotifications(): UserSettingsResetResult
}

/** 无服务端（离线预览、单测默认）：当作 v3 服务端没有该接口。 */
object UnavailableUserSettingsRepository : UserSettingsRepository {
    private fun missing(): Nothing = throw NetworkFailure(statusCode = 404, message = "HTTP 404")

    override suspend fun fetch(): UserSettings = missing()

    override suspend fun update(patch: UserSettingsPatch): UserSettings = missing()

    override suspend fun resetNotifications(): UserSettingsResetResult = missing()
}

class HttpUserSettingsRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : UserSettingsRepository {
    private fun token(): String =
        session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() }
            ?: throw NetworkFailure(statusCode = 401, message = "HTTP 401")

    override suspend fun fetch(): UserSettings =
        UserSettingsJson.settings(apiClient.get<JsonElement>(UserSettingsEndpoints.settings, bearerToken = token()))

    override suspend fun update(patch: UserSettingsPatch): UserSettings =
        UserSettingsJson.settings(apiClient.patch<JsonObject, JsonElement>(UserSettingsEndpoints.update, patch.toJson(), bearerToken = token()))

    override suspend fun resetNotifications(): UserSettingsResetResult =
        UserSettingsJson.reset(
            apiClient.post<JsonObject, JsonElement>(UserSettingsEndpoints.resetNotifications, JsonObject(emptyMap()), bearerToken = token()),
        )
}
