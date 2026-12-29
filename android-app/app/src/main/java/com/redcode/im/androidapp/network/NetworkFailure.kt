package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.model.GROUP_MEMBER_PROFILE_RESTRICTED_CODE

open class NetworkFailure(
    val statusCode: Int? = null,
    message: String,
    cause: Throwable? = null,
    /** 服务端错误体里的业务码（如 40305）；非 JSON 错误体或旧调用为 null。 */
    val code: Int? = null,
    /**
     * message 由客户端按当前界面语言生成（不是服务端原文）：界面直接显示，不再按服务端错误规则替换成分类提示
     * （T051 审查 F4）。状态码仍保留，供会话结束等逻辑按 401 / 404 判断。
     */
    val clientLocalized: Boolean = false,
    /** 非 2xx 响应的响应头（键小写）；需要读取 `Retry-After` 等头的调用方使用（023 兑换码限流）。 */
    val responseHeaders: Map<String, String> = emptyMap(),
    /** 非 2xx 响应的原始响应体；需要读取错误体附加字段（如 `starts_at`）的调用方使用。 */
    val responseBody: String? = null,
) : Exception(message, cause)

/**
 * 服务端判定客户端版本过低（HTTP 426 或响应体 `code = 42601`，011 FR-052）。
 *
 * 继承 [NetworkFailure]，既有按 NetworkFailure 处理错误的调用方行为不变；
 * 升级提示界面由后续 UI 任务按此类型接入。
 */
class ClientUpgradeRequiredException(
    statusCode: Int? = HTTP_STATUS,
    message: String,
    cause: Throwable? = null,
) : NetworkFailure(statusCode = statusCode, message = message, cause = cause, code = ERROR_CODE) {
    companion object {
        const val HTTP_STATUS = 426
        const val ERROR_CODE = 42601

        /** 是否为“版本过低”响应：状态码 426，或响应体 `code` 为 42601。 */
        fun matches(statusCode: Int?, errorCode: Int?): Boolean = statusCode == HTTP_STATUS || errorCode == ERROR_CODE
    }
}

/**
 * 是否为「群成员资料仅群主/管理员可见」拒绝：HTTP 403 + 业务码 40305。
 * 资料卡、用户详情与好友申请都可能返回，界面统一提示「无权查看该成员资料」。
 */
fun Throwable.isGroupMemberProfileRestricted(): Boolean =
    generateSequence(this) { it.cause }.take(8).any {
        it is NetworkFailure && it.statusCode == 403 && it.code == GROUP_MEMBER_PROFILE_RESTRICTED_CODE
    }
