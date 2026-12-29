package com.redcode.im.androidapp.network

import java.io.IOException
import java.net.UnknownHostException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class NetworkDiagnosticsTest {
    private val env =
        DiagnosticsEnvironment(
            appVersionName = "2.0.86",
            appVersionCode = 87,
            androidRelease = "15",
            sdkInt = 35,
            deviceModel = "Pixel 8 Pro",
            apiHost = "redcode-im-api.imchatly.com",
            proxy = "未设置",
            nowMillis = 1_793_000_000_000L,
            timeZoneId = "Indian/Antananarivo",
        )

    @Test
    fun recordsSuccessAndFailure_withoutQueryString() {
        val diagnostics = NetworkDiagnostics()
        diagnostics.recordSuccess("GET", "https://api.example.com/settings/user-agreement?token=SECRET", 200, 120L, nowMillis = 1L)
        diagnostics.recordFailure("POST", "https://api.example.com/auth/login?x=1", UnknownHostException("h"), 40L, nowMillis = 2L)

        val events = diagnostics.snapshot()
        assertEquals(2, events.size)
        assertEquals("/settings/user-agreement", events[0].path)
        assertEquals("api.example.com", events[0].host)
        assertEquals(200, events[0].statusCode)
        assertNull(events[0].cause)
        assertEquals(NetworkFailureCause.Dns, events[1].cause)
        assertTrue(events[1].detail!!.startsWith("UnknownHostException"))
        assertEquals(events[1], diagnostics.lastFailure())
    }

    @Test
    fun httpErrorStatus_stillCountsAsReachingTheServer() {
        val diagnostics = NetworkDiagnostics()
        diagnostics.recordSuccess("GET", "https://a/x", 503, 10L, nowMillis = 1L)
        assertNull(diagnostics.lastFailure())
        assertEquals(503, diagnostics.snapshot().single().statusCode)
    }

    @Test
    fun ringBuffer_isBounded_andKeepsNewest() {
        val diagnostics = NetworkDiagnostics(capacity = 3)
        repeat(5) { diagnostics.recordSuccess("GET", "https://a/p$it", 200, 1L, nowMillis = it.toLong()) }
        assertEquals(listOf("/p2", "/p3", "/p4"), diagnostics.snapshot().map { it.path })
        assertEquals(40, NetworkDiagnostics().capacity)
    }

    @Test
    fun recording_isThreadSafe() {
        val diagnostics = NetworkDiagnostics(capacity = 40)
        val pool = Executors.newFixedThreadPool(8)
        val done = CountDownLatch(8)
        repeat(8) { t ->
            pool.execute {
                repeat(500) { i ->
                    if (i % 2 == 0) {
                        diagnostics.recordSuccess("GET", "https://a/t$t-$i", 200, 1L, nowMillis = i.toLong())
                    } else {
                        diagnostics.recordFailure("GET", "https://a/t$t-$i", IOException("x"), 1L, nowMillis = i.toLong())
                    }
                    diagnostics.snapshot()
                }
                done.countDown()
            }
        }
        assertTrue(done.await(20, TimeUnit.SECONDS))
        pool.shutdownNow()
        assertEquals(40, diagnostics.snapshot().size)
    }

    @Test
    fun report_containsEnvironmentAndRecentRequests_butNoSecrets() {
        val diagnostics = NetworkDiagnostics()
        diagnostics.recordSuccess("GET", "https://redcode-im-api.imchatly.com/healthz?token=SECRET", 200, 80L, nowMillis = 1L)
        diagnostics.recordFailure(
            "POST",
            "https://redcode-im-api.imchatly.com/auth/login",
            IOException("fail Bearer abc.def.ghi https://x/y?password=hunter2"),
            2400L,
            nowMillis = 2L,
        )

        val report = diagnostics.buildReport(env)

        assertTrue(report, report.contains("2.0.86"))
        assertTrue(report.contains("87"))
        assertTrue(report.contains("Android 15"))
        assertTrue(report.contains("Pixel 8 Pro"))
        assertTrue(report.contains("redcode-im-api.imchatly.com"))
        assertTrue(report.contains("Indian/Antananarivo"))
        assertTrue(report.contains("/auth/login"))
        assertTrue(report.contains("2400ms"))
        assertTrue(report.contains(NetworkFailureCause.Unknown.label))
        for (secret in listOf("SECRET", "abc.def.ghi", "hunter2", "?token", "?password")) {
            assertFalse("报告不应包含 $secret", report.contains(secret))
        }
    }

    @Test
    fun emptyReport_saysSo() {
        assertTrue(NetworkDiagnostics().buildReport(env).contains("暂无记录"))
    }

    @Test
    fun currentEnvironment_readsHostAndProxyWithoutCredentials() {
        val previousHost = System.getProperty("https.proxyHost")
        val previousPort = System.getProperty("https.proxyPort")
        try {
            System.clearProperty("http.proxyHost")
            System.setProperty("https.proxyHost", "proxy.corp")
            System.setProperty("https.proxyPort", "3128")
            val current = DiagnosticsEnvironment.current("2.0.86", 87, "https://redcode-im-api.imchatly.com/")
            assertEquals("redcode-im-api.imchatly.com", current.apiHost)
            assertEquals("已设置 proxy.corp:3128", current.proxy)
            assertTrue(current.timeZoneId.isNotBlank())

            System.clearProperty("https.proxyHost")
            System.clearProperty("https.proxyPort")
            assertEquals("未设置", DiagnosticsEnvironment.current("v", 1, "https://a.example").proxy)
        } finally {
            if (previousHost == null) System.clearProperty("https.proxyHost") else System.setProperty("https.proxyHost", previousHost)
            if (previousPort == null) System.clearProperty("https.proxyPort") else System.setProperty("https.proxyPort", previousPort)
        }
    }
}
