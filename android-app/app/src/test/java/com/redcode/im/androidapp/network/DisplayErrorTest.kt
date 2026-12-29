package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.networkStringRes
import java.io.IOException
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Test

class DisplayErrorTest {
    @Test
    fun networkFailures_dropTechnicalMessageAndKeepOnlyTheKind() {
        val dns = IOException(
            "HTTP GET https://demo-api.example.com/chats 失败 UnknownHostException: Unable to resolve host",
            UnknownHostException("demo-api.example.com"),
        ).toDisplayError("加载会话失败")
        assertNull(dns.message)
        assertEquals(NetworkErrorKind.Connection, dns.network?.kind)
        assertEquals(R.string.network_unstable, dns.networkStringRes())

        val timeout = SocketTimeoutException("timeout").toDisplayError("fallback")
        assertNull(timeout.message)
        assertEquals(R.string.network_request_timeout, timeout.networkStringRes())

        val unavailable = NetworkFailure(503, "upstream connect error").toDisplayError("fallback")
        assertNull(unavailable.message)
        assertEquals(R.string.service_unavailable, unavailable.networkStringRes())
    }

    @Test
    fun businessAndMessageLessFailures_keepServerCopyOrFallback() {
        val business = NetworkFailure(409, "群已满").toDisplayError("fallback")
        assertEquals("群已满", business.message)
        assertNull(business.network)
        assertNull(business.networkStringRes())

        val messageLess = IllegalStateException().toDisplayError("加载会话失败")
        assertEquals("加载会话失败", messageLess.message)
        assertFalse(messageLess.network != null)
    }
}
