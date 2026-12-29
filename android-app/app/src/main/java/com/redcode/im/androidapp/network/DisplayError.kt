package com.redcode.im.androidapp.network

/**
 * 面向界面的错误：网络类错误只携带类别，由界面层按应用语言映射，原始异常文本不外露；
 * 非网络错误沿用服务端业务文案，缺失时使用调用方给出的兜底文案。
 * 服务端错误同时带上 HTTP 状态码与业务码（T051），界面层据此按码本地化，不依赖服务端文案语言。
 */
data class DisplayError(
    val message: String?,
    val network: NetworkErrorPresentation?,
    val statusCode: Int? = null,
    val code: Int? = null,
    /** 调用方的场景兜底文案：服务端错误认不出时显示它，不回显原文（T051 审查 F3）。 */
    val fallback: String? = null,
)

fun Throwable.toDisplayError(fallback: String): DisplayError {
    val presentation = networkErrorPresentation()
    val failure = this as? NetworkFailure
    return DisplayError(
        message = if (presentation == null) message ?: fallback else null,
        network = presentation,
        // 客户端已本地化的失败不带状态码，界面按旧规则原样显示（T051 审查 F4）。
        statusCode = failure?.statusCode.takeIf { presentation == null && failure?.clientLocalized != true },
        code = failure?.code.takeIf { presentation == null },
        fallback = fallback,
    )
}
