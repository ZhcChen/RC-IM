package com.redcode.im.androidapp.data.translation

/** 服务端翻译支持的语言；`code` 与 `/translate` 接口的 source/target 一致（语言代码由服务端按所用模型处理）。 */
enum class TranslationLanguage(val code: String) {
    Zh("zh"),
    En("en"),
    Es("es"),
    ;

    companion object {
        /** 界面可选的翻译语言（不含中文）。 */
        val selectable: List<TranslationLanguage> = entries.filter { it != Zh }

        /**
         * 目标语言可选项：默认同 [selectable]；账号有 `i18n.translation_zh` 权益时额外含简体中文（顺序同 [entries]）。
         * 权益变化（WS `entitlements_update`）后用新权益重新取即可；西语固定版账号没有该权益，行为不变。
         */
        fun targetOptions(entitlements: com.redcode.im.androidapp.data.entitlements.Entitlements): List<TranslationLanguage> =
            entries.filter { it != Zh || entitlements.translationZh }

        fun fromCode(code: String): TranslationLanguage? = entries.firstOrNull { it.code == code }
    }
}

/** 服务端单条文本上限（按 Unicode 字符计）。 */
const val MAX_TRANSLATION_CHARS = 5000

/** 翻译失败的稳定分类；界面按它选文案，`TranslationFailure.code` 保留服务端原因用于诊断。 */
enum class TranslationFailureKind {
    /** 服务端未启用翻译或未配置密钥。 */
    Disabled,

    /** 触发每分钟请求上限。 */
    RateLimited,

    /** 请求不合法（空文本、语言不支持等）。 */
    InvalidRequest,

    /** 文本超过上限。 */
    TextTooLong,

    /** 全局端到端加密模式下服务端拒绝云翻译。 */
    E2eeDisabled,

    /** 上游翻译服务暂时不可用（额度、限流、密钥或服务异常），客户端无需区分。 */
    Upstream,

    /** 无法连接服务器。 */
    Network,

    /** 请求超时。 */
    Timeout,

    /** 没有登录会话。 */
    SignedOut,

    /** 无法归类。 */
    Unknown,
}

class TranslationFailure(
    val kind: TranslationFailureKind,
    /** 服务端返回的稳定错误码（如 `translation.quota_exceeded`）或校验原因，不含原文。 */
    val code: String? = null,
    val statusCode: Int? = null,
    cause: Throwable? = null,
) : Exception("${kind.name}${code?.let { ": $it" } ?: ""}", cause)

data class TranslationResult(
    val text: String,
    val source: TranslationLanguage,
    val target: TranslationLanguage,
    /** 是否来自缓存（服务端缓存或本机会话缓存）。 */
    val cached: Boolean = false,
)
