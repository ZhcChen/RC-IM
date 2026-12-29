package com.redcode.im.androidapp.network

import java.io.EOFException
import java.io.IOException
import java.io.InterruptedIOException
import java.net.ConnectException
import java.net.NoRouteToHostException
import java.net.SocketException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.security.cert.CertPathValidatorException
import java.security.cert.CertificateException
import java.util.concurrent.TimeoutException
import javax.net.ssl.SSLHandshakeException
import javax.net.ssl.SSLPeerUnverifiedException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class NetworkFailureCauseTest {
    private fun cause(error: Throwable) = classifyNetworkFailure(error)

    @Test
    fun timeouts_areClassified() {
        assertEquals(NetworkFailureCause.Timeout, cause(SocketTimeoutException("timeout")))
        assertEquals(NetworkFailureCause.Timeout, cause(TimeoutException("x")))
        // OkHttp callTimeout 抛出的是带 "timeout" 文本的 InterruptedIOException
        assertEquals(NetworkFailureCause.Timeout, cause(InterruptedIOException("timeout")))
        assertEquals(
            NetworkFailureCause.Timeout,
            cause(ConnectException("failed to connect to /1.2.3.4 (port 443) after 15000ms: ETIMEDOUT")),
        )
    }

    @Test
    fun dnsFailure_isClassified() {
        assertEquals(NetworkFailureCause.Dns, cause(UnknownHostException("Unable to resolve host \"a.b\"")))
    }

    @Test
    fun refusedResetAndUnreachable_areClassified() {
        assertEquals(
            NetworkFailureCause.ConnectionRefused,
            cause(ConnectException("failed to connect: ECONNREFUSED (Connection refused)")),
        )
        assertEquals(NetworkFailureCause.ConnectionReset, cause(SocketException("Connection reset")))
        assertEquals(NetworkFailureCause.ConnectionReset, cause(SocketException("Broken pipe")))
        assertEquals(NetworkFailureCause.ConnectionReset, cause(EOFException("\\n not found: limit=0")))
        assertEquals(NetworkFailureCause.Unreachable, cause(NoRouteToHostException("No route to host")))
        assertEquals(NetworkFailureCause.Unreachable, cause(SocketException("Network is unreachable")))
        assertEquals(
            NetworkFailureCause.Unreachable,
            cause(ConnectException("connect failed: ENETUNREACH (Network is unreachable)")),
        )
    }

    @Test
    fun certificateProblems_areTlsCertificate_evenWhenWrappedByHandshake() {
        assertEquals(NetworkFailureCause.TlsCertificate, cause(SSLPeerUnverifiedException("Hostname mismatch")))
        assertEquals(NetworkFailureCause.TlsCertificate, cause(CertificateException("expired")))
        val handshake =
            SSLHandshakeException("Chain validation failed")
                .apply { initCause(CertPathValidatorException("Trust anchor for certification path not found.")) }
        assertEquals(NetworkFailureCause.TlsCertificate, cause(handshake))
    }

    @Test
    fun otherSslErrors_areTlsHandshake() {
        assertEquals(
            NetworkFailureCause.TlsHandshake,
            cause(SSLHandshakeException("Connection closed by peer")),
        )
    }

    @Test
    fun proxyErrors_areClassified() {
        assertEquals(
            NetworkFailureCause.Proxy,
            cause(IOException("Unexpected response code for CONNECT: 407 Proxy Authentication Required")),
        )
        assertEquals(NetworkFailureCause.Proxy, cause(IOException("Tunnel failed with proxy")))
    }

    @Test
    fun causeChain_isWalked_andBounded() {
        val nested = RuntimeException("wrap", IllegalStateException("x", UnknownHostException("h")))
        assertEquals(NetworkFailureCause.Dns, cause(nested))

        // 超过 16 层的链不会无限循环
        var deep: Throwable = UnknownHostException("deep")
        repeat(30) { deep = RuntimeException("w$it", deep) }
        assertEquals(NetworkFailureCause.Unknown, cause(deep))
        // 自引用/环不会死循环
        val loop = RuntimeException("loop")
        loop.initCause(RuntimeException("inner", loop))
        assertEquals(NetworkFailureCause.Unknown, cause(loop))
    }

    @Test
    fun unrecognized_isUnknown_andLabelsExist() {
        assertEquals(NetworkFailureCause.Unknown, cause(IllegalArgumentException("bad")))
        assertEquals(NetworkFailureCause.Unknown, cause(ConnectException("something else")))
        assertTrue(NetworkFailureCause.values().all { it.label.isNotBlank() })
        assertFalse(NetworkFailureCause.values().map { it.label }.toSet().size < NetworkFailureCause.values().size)
    }

    @Test
    fun detail_stripsQueryTokensAndLength() {
        val detail =
            sanitizeNetworkDetail(
                IOException("boom https://api.example.com/x?token=SECRET&y=1 Bearer abc.def.ghi " + "z".repeat(500)),
            )
        assertFalse(detail.contains("SECRET"))
        assertFalse(detail.contains("abc.def.ghi"))
        assertFalse(detail.contains("?token"))
        assertTrue(detail.startsWith("IOException:"))
        assertTrue(detail.length <= 230)
    }
}
