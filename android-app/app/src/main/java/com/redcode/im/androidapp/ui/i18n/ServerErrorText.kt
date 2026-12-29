package com.redcode.im.androidapp.ui.i18n

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AppLanguage

/**
 * 服务端错误 -> 当前界面语言文案（T051，与 iOS / macOS 共享层 `ServerErrorText.swift` 同规则）。
 *
 * 业务码来源：`api/src/error.rs` `AppError::error_code`（全部错误响应都经它生成）。分两类：
 * - 语义固定的码（[dedicatedRes]）：一个码只对应一种情况，直接按码本地化，不看服务端文案；
 * - 通用码（[categoryRes]：40001/40002、40301、40401、40901/40902、42201/42202、50001、501xx–503xx）：
 *   同一个码承载多种文案，先查中文文案表（`ServerMessageText.kt`），再看原文语言是否与界面一致，都不行才用分类提示。
 *
 * 原文语言：请求头 `X-App-Lang` 中文界面发 `zh`、其余发 `es`（[AppText.serverLanguageHeader]），所以西语界面收到西语原文、
 * 简体中文界面收到中文原文，可直接显示；其余界面（含繁體中文）显示分类提示，原文可读时附在括号里。
 */
object ServerErrorText {
    /** 语义固定的业务码 -> 文案资源。 */
    val dedicatedRes: Map<Int, Int> = mapOf(
        40003 to R.string.g3_session_expired, // TokenExpired
        40004 to R.string.g3_wrong_credentials, // InvalidCredentials
        40302 to R.string.server_error_forbidden, // InsufficientPermission
        40303 to R.string.v4_friend_request_privacy_denied, // FriendRequestNotAllowed
        40304 to R.string.v4_groups_join_banned_title, // 邀请链接：被该群封禁
        40305 to R.string.group_member_profile_restricted, // MemberProfileRestricted
        40306 to R.string.v4_019c_peer_account_deleted_send, // PeerAccountDeleted
        40410 to R.string.server_error_account_deleted, // AccountDeleted
        40411 to R.string.server_msg_qr_expired, // UserQrCodeInvalid
        40903 to R.string.v4_groups_join_member_title, // 邀请链接：已在群内
        41001 to R.string.v4_groups_join_expired_title,
        41002 to R.string.v4_groups_join_full_title,
        41003 to R.string.v4_groups_join_revoked_title,
        41004 to R.string.v4_groups_join_dissolved_title,
        42601 to R.string.server_error_upgrade_required, // ClientUpgradeRequired
        42901 to R.string.server_msg_request_too_frequent, // RateLimitExceeded
        42902 to R.string.server_msg_request_too_frequent, // TooManyRequests
    )

    /** 通用业务码 -> 分类提示资源。 */
    val categoryRes: Map<Int, Int> = mapOf(
        40001 to R.string.g3_session_expired,
        40002 to R.string.g3_session_expired,
        40301 to R.string.server_error_forbidden,
        40401 to R.string.server_error_not_found,
        40901 to R.string.server_error_conflict,
        40902 to R.string.server_error_conflict,
        42201 to R.string.server_error_invalid_request,
        42202 to R.string.server_error_invalid_request,
        50001 to R.string.error_unexpected_generic,
        50101 to R.string.service_unavailable,
        50201 to R.string.service_unavailable,
        50301 to R.string.service_unavailable,
        50302 to R.string.service_unavailable,
    )

    /** 解析结果（纯数据，便于单测按语言断言）。 */
    sealed interface Resolution {
        /** 原文与界面同语言，直接显示。 */
        data class Raw(val text: String) : Resolution

        /** 本地化提示；[detail] 为附在括号里的服务端原文（可空）。 */
        data class Localized(@StringRes val resId: Int, val detail: String? = null) : Resolution
    }

    @StringRes
    fun categoryRes(code: Int?, statusCode: Int): Int? {
        code?.let { categoryRes[it] }?.let { return it }
        return when (statusCode) {
            400, 422 -> R.string.server_error_invalid_request
            401 -> R.string.g3_session_expired
            403 -> R.string.server_error_forbidden
            404, 410 -> R.string.server_error_not_found
            409 -> R.string.server_error_conflict
            426 -> R.string.server_error_upgrade_required
            429 -> R.string.server_msg_request_too_frequent
            in 500..599 -> R.string.service_unavailable
            else -> null
        }
    }

    /**
     * 服务端原文的语言（启发式）。服务端底稿是中文，`es` 请求头下按对照表译成西语，但约百余处英文字面量
     * （如 `Room not found`、`Invalid user ID in token`）在任何请求头下都原样返回，不能当成西语直出。
     */
    enum class RawLanguage { Chinese, Spanish, English, Unknown }

    /** 西语特有字母与标点：出现即判为西语。 */
    private val spanishMarkers: Set<Char> = "áéíóúñü¿¡ÁÉÍÓÚÑÜ".toSet()

    /** 英文常见词（含服务端英文错误文案的高频词）；都不是西语单词。与 iOS `ServerErrorText.swift` 保持一致。 */
    private val englishWords: Set<String> = setOf(
        "the", "is", "are", "was", "were", "be", "been", "not", "you", "your", "this", "that", "of", "to", "in",
        "for", "with", "from", "by", "on", "and", "or", "has", "have", "does", "do", "can", "cannot", "must",
        "should", "only", "already", "found", "invalid", "failed", "failure", "missing", "required", "denied",
        "forbidden", "unauthorized", "expired", "unknown", "unsupported", "exceeded", "allowed", "member", "user",
        "room", "group", "message", "file", "token", "request", "bad", "gateway", "internal", "server", "service",
        "unavailable", "too", "many", "please", "try", "again", "rule", "settings", "admin", "invitation", "join",
        "status", "owner", "id", "muted", "banned", "members", "joinable", "approved", "reviewed", "pagination",
        "bounds", "cursor", "key", "object",
    )

    /** 西语常见虚词；与英文词表无交集。 */
    private val spanishWords: Set<String> = setOf(
        "el", "la", "los", "las", "de", "del", "que", "no", "se", "es", "en", "un", "una", "por", "para", "con",
        "su", "sus", "al", "ya", "son", "este", "esta", "puede", "debe", "sin", "y", "o", "lo", "le", "les",
    )

    private val wordSplitter = Regex("[^\\p{L}]+")

    /** 判断原文语言：含中日韩字符为中文；含西语特征字符为西语；否则比较两个词表的命中数（平局判西语，都没命中为 Unknown）。 */
    fun rawLanguage(raw: String): RawLanguage {
        if (containsCjk(raw)) return RawLanguage.Chinese
        if (raw.any { it in spanishMarkers }) return RawLanguage.Spanish
        val words = raw.lowercase().split(wordSplitter).filter { it.isNotEmpty() }
        val english = words.count { it in englishWords }
        val spanish = words.count { it in spanishWords }
        return when {
            english > spanish -> RawLanguage.English
            spanish > 0 -> RawLanguage.Spanish
            else -> RawLanguage.Unknown
        }
    }

    /** 原文超过这个长度不展示（服务端正常提示都是短句，过长的多半是内部错误或响应体）。 */
    const val MAX_DISPLAYABLE_LENGTH = 120

    /** 内部细节特征：源码文件、路径、Rust 路径、Java 堆栈、地址，以及存储 / 数据库 / 网络底层错误关键词（与 iOS 一致）。 */
    private val internalDetailPatterns: List<Regex> = listOf(
        "\\b[\\w-]+\\.(rs|swift|kt|java|go|py|js|ts|php|rb)\\b",
        "(^|[\\s(=:'\"])(/[\\w.@-]+){2,}",
        "[A-Za-z]:\\\\",
        "::",
        "\\bat [\\w$.]+\\(",
        "0x[0-9a-fA-F]{6,}",
        "panicked|backtrace|traceback|exception|stack ?trace|sqlx|postgres|redis|dispatch failure|" +
            "error sending request|connection refused|os error|io error",
    ).map { Regex(it, RegexOption.IGNORE_CASE) }

    /** 原文能否展示给用户（直出或附注）：非空短句，不含标记 / JSON 字符、换行与内部细节特征，也不是系统异常文本。 */
    fun isDisplayableRaw(raw: String): Boolean {
        if (raw.isEmpty() || raw.length > MAX_DISPLAYABLE_LENGTH) return false
        if (raw.any { it in "<>{}\t\n\r" }) return false
        if (internalDetailPatterns.any { it.containsMatchIn(raw) }) return false
        return localizeSystemExceptionText(raw) == null
    }

    /** 5xx 或 5xxxx 业务码：原文多为内部错误（存储、缓存、第三方 SDK 原始错误），一律不直出也不附注。 */
    fun isServerFault(code: Int?, statusCode: Int): Boolean = statusCode >= 500 || (code ?: 0) >= 50000

    /**
     * 原文是否与界面同语言（可直接显示）：西语界面 + 西语（或无法判断、但非英文非中文）原文；
     * 简体中文界面 + 中文原文；英文界面 + 英文原文。西语界面永远不直出英文。
     */
    fun rawMatchesLanguage(raw: String, language: AppLanguage): Boolean {
        val rawLanguage = rawLanguage(raw)
        return when (language) {
            AppLanguage.Spanish -> rawLanguage == RawLanguage.Spanish || rawLanguage == RawLanguage.Unknown
            AppLanguage.SimplifiedChinese -> rawLanguage == RawLanguage.Chinese
            AppLanguage.English -> rawLanguage == RawLanguage.English
            else -> false
        }
    }

    /** 原文能否附在分类提示后：中文原文只给中文界面（繁體读得懂简体）；英文原文不给西语界面；西语原文所有界面都附。 */
    fun rawUsableAsDetail(raw: String, language: AppLanguage): Boolean = when (rawLanguage(raw)) {
        RawLanguage.Chinese -> language.isChinese
        RawLanguage.English -> language != AppLanguage.Spanish
        RawLanguage.Spanish, RawLanguage.Unknown -> true
    }

    /**
     * 服务端错误（带 HTTP 状态码）-> 解析结果。顺序：语义固定的码 → 已知中文文案表 → 同语言原文 → 分类提示（+原文）。
     * 5xx、过长或带内部细节特征的原文视为没有原文。
     * 状态码与业务码都认不出且原文不可直出时返回 null，调用方用自己的场景兜底文案。
     */
    fun resolve(statusCode: Int, code: Int?, raw: String?, language: AppLanguage): Resolution? {
        code?.let { dedicatedRes[it] }?.let { return Resolution.Localized(it) }
        val text = raw?.trim().orEmpty()
        serverMessageRes(text)?.let { return Resolution.Localized(it) }
        val hasRaw = !text.startsWith("HTTP ") && !isServerFault(code, statusCode) && isDisplayableRaw(text)
        if (hasRaw && rawMatchesLanguage(text, language)) return Resolution.Raw(text)
        val category = categoryRes(code, statusCode) ?: return null
        val detail = text.takeIf { hasRaw && rawUsableAsDetail(it, language) }
        return Resolution.Localized(category, detail)
    }

    /** 分类提示后面要接括号原文：去掉末尾句号，避免“。（…）”“. (…)”。 */
    fun trimTerminalPunctuation(text: String): String = text.trimEnd('.', '。', '!', '！', '।')

    /** 按当前界面语言渲染；带参数的中文模板（上传限制等）沿用 [localizeServerMessage]。 */
    fun localize(statusCode: Int, code: Int?, raw: String?, language: AppLanguage = AppText.currentLanguage()): String? {
        if (code == null || dedicatedRes[code] == null) {
            // 带参数模板（如“文件大小超出限制，最大允许 N MB”）只在中文文案表里，命中即按模板本地化。
            val templated = localizeTemplate(raw)
            if (templated != null) return templated
        }
        return when (val resolution = resolve(statusCode, code, raw, language)) {
            is Resolution.Raw -> resolution.text
            is Resolution.Localized -> {
                val summary = AppText.string(resolution.resId)
                val detail = resolution.detail
                if (detail == null || detail == summary) {
                    summary
                } else {
                    AppText.string(R.string.server_error_with_detail, trimTerminalPunctuation(summary), detail)
                }
            }
            null -> null
        }
    }
}
