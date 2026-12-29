package com.redcode.im.androidapp.network

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.realtime.mapHandshakeFailure
import java.io.IOException
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.Serializable
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T031：任一接口 / WS 握手 426 或 42601 都会置位升级信号；其它错误不会。 */
class ClientUpgradeSignalTest {
    @Serializable
    private data class Reply(val value: String)

    private suspend fun request(response: HttpResponse, signal: ClientUpgradeSignal) {
        runCatching {
            APIClient(RedCodeEnvironment.localEmulator(), RecordingTransport(response), upgradeSignal = signal)
                .get<Reply>(APIEndpoint(HTTPMethod.GET, "/rooms"), "t")
        }
    }

    @Test
    fun apiClient_raisesOn426And42601Only() =
        runTest {
            val signal426 = ClientUpgradeSignal()
            request(HttpResponse(426, """{"code":42601,"message":"old"}"""), signal426)
            assertTrue(signal426.raised.value)

            val signal42601 = ClientUpgradeSignal()
            request(HttpResponse(400, """{"code":42601,"message":"old"}"""), signal42601)
            assertTrue(signal42601.raised.value)

            val other = ClientUpgradeSignal()
            request(HttpResponse(401, """{"code":40004,"message":"bad"}"""), other)
            request(HttpResponse(500, "oops"), other)
            request(HttpResponse(200, """{"value":"ok"}"""), other)
            assertFalse(other.raised.value)
        }

    @Test
    fun webSocketHandshake426_raises_resetClears() {
        val signal = ClientUpgradeSignal()
        mapHandshakeFailure(IOException("503"), 503, signal)
        assertFalse(signal.raised.value)
        mapHandshakeFailure(IOException("426"), 426, signal)
        assertTrue(signal.raised.value)
        signal.reset()
        assertFalse(signal.raised.value)
    }
}
