package com.redcode.im.androidapp.network

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.EOFException
import java.io.InterruptedIOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.security.cert.CertificateException
import java.util.concurrent.TimeoutException
import javax.net.ssl.SSLException
import javax.net.ssl.SSLPeerUnverifiedException

/**
 * 网络请求失败的原因分类，只用于诊断与展示，不改变业务层对 [NetworkErrorKind] 的处理。
 * 收到服务端响应（即使是 4xx/5xx）不属于网络失败，不在此分类。
 */
enum class NetworkFailureCause(@StringRes private val labelRes: Int) {
    /** 请求或连接超时（含 OkHttp 的整体调用超时）。 */
    Timeout(R.string.g4_net_cause_timeout),

    /** 域名解析失败（DNS 不可用、被污染或无网络）。 */
    Dns(R.string.g4_net_cause_dns),

    /** 目标主机拒绝连接。 */
    ConnectionRefused(R.string.g4_net_cause_refused),

    /** 连接被对端或中间设备重置、提前断开。 */
    ConnectionReset(R.string.g4_net_cause_reset),

    /** 网络不可达（无路由、断网、防火墙直接丢弃）。 */
    Unreachable(R.string.g4_net_cause_unreachable),

    /** TLS 证书校验失败（根证书缺失、系统时间错误、被中间设备替换证书）。 */
    TlsCertificate(R.string.g4_net_cause_tls_cert),

    /** TLS 握手失败但不是证书问题（协议被拦截、中途被断开）。 */
    TlsHandshake(R.string.g4_net_cause_tls_handshake),

    /** 代理相关错误。 */
    Proxy(R.string.g4_net_cause_proxy),

    /** 无法归类。 */
    Unknown(R.string.g4_net_cause_unknown),
    ;

    val label: String get() = AppText.string(labelRes)
}

private const val MAX_CAUSE_DEPTH = 16

/** 沿 cause 链（最多 16 层，防环）收集异常。 */
private fun causeChain(error: Throwable): List<Throwable> {
    val seen = LinkedHashSet<Throwable>()
    var current: Throwable? = error
    while (current != null && seen.size < MAX_CAUSE_DEPTH && seen.add(current)) {
        current = current.cause
    }
    return seen.toList()
}

private fun Throwable.text(): String = (message ?: "").lowercase()

/**
 * 把底层异常归类。优先看类型，再看系统错误文本（Android 的 ConnectException 往往只有文本里带 ECONNREFUSED 等）。
 * 优先级：TLS 证书 > TLS 握手 > DNS > 超时 > 代理 > 拒绝/重置/不可达 > 未知，
 * 因为 TLS 失败常被包在更底层的异常里，先判更具体的。
 */
fun classifyNetworkFailure(error: Throwable): NetworkFailureCause {
    val chain = causeChain(error)
    if (chain.any { it is SSLPeerUnverifiedException || it is CertificateException }) {
        return NetworkFailureCause.TlsCertificate
    }
    if (chain.any { it is SSLException }) {
        return if (chain.any { it.text().let { t -> "certificate" in t || "trust anchor" in t } }) {
            NetworkFailureCause.TlsCertificate
        } else {
            NetworkFailureCause.TlsHandshake
        }
    }
    if (chain.any { it is UnknownHostException }) return NetworkFailureCause.Dns
    if (chain.any { it is SocketTimeoutException || it is TimeoutException }) return NetworkFailureCause.Timeout
    if (chain.any { it is InterruptedIOException && "timeout" in it.text() }) return NetworkFailureCause.Timeout
    if (chain.any { "etimedout" in it.text() || "timed out" in it.text() }) return NetworkFailureCause.Timeout
    if (chain.any { "proxy" in it.text() || "tunnel failed" in it.text() }) return NetworkFailureCause.Proxy
    if (chain.any {
            it is NoRouteToHostException ||
                "unreachable" in it.text() || "enetunreach" in it.text() || "ehostunreach" in it.text() ||
                "no route to host" in it.text()
        }
    ) {
        return NetworkFailureCause.Unreachable
    }
    if (chain.any { it is ConnectException && ("refused" in it.text() || "econnrefused" in it.text()) } ||
        chain.any { "econnrefused" in it.text() || "connection refused" in it.text() }
    ) {
        return NetworkFailureCause.ConnectionRefused
    }
    if (chain.any {
            (it is SocketException && ("reset" in it.text() || "broken pipe" in it.text() || "connection closed" in it.text())) ||
                "econnreset" in it.text() || "epipe" in it.text() || it is EOFException
        }
    ) {
        return NetworkFailureCause.ConnectionReset
    }
    return NetworkFailureCause.Unknown
}

private val QUERY_STRING = Regex("""\?[^\s,)"']*""")
private val BEARER_TOKEN = Regex("""(?i)bearer\s+\S+""")
private const val MAX_DETAIL_LENGTH = 220

/** 去掉查询串与令牌、压缩空白并截断，避免把参数或凭据写进诊断信息。 */
fun sanitizeNetworkDetail(error: Throwable): String {
    val raw = "${error.javaClass.simpleName}: ${error.message ?: ""}"
    val cleaned =
        raw
            .replace(QUERY_STRING, "")
            .replace(BEARER_TOKEN, "Bearer ***")
            .replace(Regex("""\s+"""), " ")
            .trim()
    return if (cleaned.length > MAX_DETAIL_LENGTH) cleaned.take(MAX_DETAIL_LENGTH) + "…" else cleaned
}
