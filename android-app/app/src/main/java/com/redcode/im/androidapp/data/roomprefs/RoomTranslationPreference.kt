package com.redcode.im.androidapp.data.roomprefs

import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.APIEndpoint
import com.redcode.im.androidapp.network.HTTPMethod
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.encodeToString
import kotlinx.serialization.json.JsonObject

/**
 * 019 FR-030：按会话自动翻译（`PUT /rooms/{room_id}/translation-preference`）。
 * mode：0 跟随账号、1 开启、2 关闭；peerLang：对方语言 `zh` / `en` / `es`，null 表示自动识别。
 * 当前值来自 `/chats` 的 `translate_mode` / `translate_peer_lang`；不推实时事件，成功后刷新会话列表。
 */
enum class RoomTranslateMode(val wire: Int) {
    FollowAccount(0),
    On(1),
    Off(2),
    ;

    companion object {
        fun fromWire(value: Int): RoomTranslateMode = entries.firstOrNull { it.wire == value } ?: FollowAccount
    }
}

/** 对方语言白名单（与 `/translate` 一致）；null = 自动识别。 */
val RoomTranslatePeerLangs: List<String?> = listOf(null, "zh", "en", "es")

/** 规范化对方语言：大小写与地区写法（zh-CN、es-MX…）归到白名单，非白名单为 null（自动识别）。 */
fun normalizeRoomPeerLang(raw: String?): String? {
    val base = raw?.trim()?.lowercase()?.substringBefore('-')?.substringBefore('_')?.takeIf { it.isNotEmpty() } ?: return null
    return base.takeIf { it in setOf("zh", "en", "es") }
}

@Serializable
data class RoomTranslationPreferenceRequest(
    val mode: Int,
    /** null 时不序列化（缺省 = 自动识别）。 */
    @SerialName("peer_lang")
    val peerLang: String? = null,
)

fun roomTranslationPreferenceRequest(mode: RoomTranslateMode, peerLang: String?): RoomTranslationPreferenceRequest =
    RoomTranslationPreferenceRequest(mode = mode.wire, peerLang = normalizeRoomPeerLang(peerLang))

interface RoomTranslationPreferenceRepository {
    suspend fun update(roomId: String, mode: RoomTranslateMode, peerLang: String?)
}

class HttpRoomTranslationPreferenceRepository(
    private val apiClient: APIClient,
    private val session: StateFlow<AuthSession?>,
) : RoomTranslationPreferenceRepository {
    override suspend fun update(roomId: String, mode: RoomTranslateMode, peerLang: String?) {
        val token = session.value?.tokens?.accessToken?.takeIf { it.isNotBlank() } ?: error("not signed in")
        apiClient.send<JsonObject>(
            APIEndpoint(HTTPMethod.PUT, "/rooms/$roomId/translation-preference"),
            bearerToken = token,
            body = apiClient.json.encodeToString(roomTranslationPreferenceRequest(mode, peerLang)),
        )
    }
}

object UnavailableRoomTranslationPreferenceRepository : RoomTranslationPreferenceRepository {
    override suspend fun update(roomId: String, mode: RoomTranslateMode, peerLang: String?) = Unit
}
