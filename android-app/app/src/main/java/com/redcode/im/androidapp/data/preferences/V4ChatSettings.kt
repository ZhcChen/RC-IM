package com.redcode.im.androidapp.data.preferences

import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.booleanOrNull
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive

/**
 * 011 T050 聊天设置（设计 settings.js `chatSettings`）里本机生效的开关；默认值与设计一致。
 * 字号、背景、大表情动效、链接预览沿用外观偏好（[com.redcode.im.androidapp.ui.v4.V4Appearance]），不在这里重复保存。
 */
data class V4ChatSettings(
    /** 回车键发送（硬件键盘 / 支持回车键的输入法）。会话内设置条单独改过的会话以会话设置为准。 */
    val enterToSend: Boolean = false,
    /** 发送图片时压缩；关闭后附件面板默认勾选“原图”。 */
    val compressImages: Boolean = true,
)

interface V4ChatSettingsStore {
    val v4ChatSettings: Flow<V4ChatSettings>

    suspend fun updateV4ChatSettings(transform: (V4ChatSettings) -> V4ChatSettings)
}

class InMemoryV4ChatSettingsStore(initial: V4ChatSettings = V4ChatSettings()) : V4ChatSettingsStore {
    private val state = MutableStateFlow(initial)
    override val v4ChatSettings: Flow<V4ChatSettings> = state.asStateFlow()

    override suspend fun updateV4ChatSettings(transform: (V4ChatSettings) -> V4ChatSettings) {
        state.update(transform)
    }
}

/**
 * 会话级 `enterToSend` 与全局“回车键发送”的合并：会话记录里显式写过 `enterToSend` 才以会话为准，
 * 否则跟随全局。kotlinx 序列化默认不写默认值（false），所以旧记录里没有该键 = 从未单独设置。
 */
object ChatEnterToSendOverride {
    private const val KEY = "enterToSend"
    private val json = Json { ignoreUnknownKeys = true }

    /** 会话记录里显式保存的值；没有记录、没有该键或解析失败时为 null。 */
    fun explicitValue(raw: String?): Boolean? =
        raw?.let { runCatching { json.parseToJsonElement(it).jsonObject[KEY]?.jsonPrimitive?.booleanOrNull }.getOrNull() }

    fun effective(
        raw: String?,
        global: Boolean,
    ): Boolean = explicitValue(raw) ?: global

    /**
     * 写回会话记录：[encoded] 是按默认规则序列化的结果；本次改了回车发送、或原来就显式保存过时，把值显式写入，
     * 否则去掉该键继续跟随全局。
     */
    fun encode(
        encoded: String,
        value: Boolean,
        explicit: Boolean,
    ): String {
        val obj = runCatching { json.parseToJsonElement(encoded).jsonObject }.getOrNull() ?: return encoded
        val next = obj.toMutableMap()
        if (explicit) next[KEY] = JsonPrimitive(value) else next.remove(KEY)
        return JsonObject(next).toString()
    }
}
