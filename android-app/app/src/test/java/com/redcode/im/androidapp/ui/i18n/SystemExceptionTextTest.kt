package com.redcode.im.androidapp.ui.i18n

import com.redcode.im.androidapp.R
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Before
import org.junit.Test

class SystemExceptionTextTest {
    @Before
    fun nonCjkUi() {
        AppText.cjkUiOverride = false
    }

    @After
    fun reset() {
        AppText.cjkUiOverride = null
    }

    private fun expect(res: Int, raw: String) =
        assertEquals(raw, AppText.string(res), localizeServerMessage(raw))

    @Test
    fun connectionExceptions_mapToNetworkUnstable() {
        expect(R.string.network_unstable, "Unable to resolve host \"x\": No address associated with hostname")
        expect(R.string.network_unstable, "failed to connect to /1.2.3.4 (port 443) from /10.0.2.16 (port 5) after 10000ms")
        expect(R.string.network_unstable, "java.net.SocketException: Software caused connection abort")
        expect(R.string.network_unstable, "javax.net.ssl.SSLHandshakeException: Trust anchor for certification path not found.")
        expect(R.string.network_unstable, "unexpected end of stream on https://x/")
    }

    @Test
    fun timeoutExceptions_mapToTimeout() {
        expect(R.string.network_request_timeout, "timeout")
        expect(R.string.network_request_timeout, "SocketTimeoutException: timeout")
        expect(R.string.network_request_timeout, "Read timed out")
    }

    @Test
    fun otherExceptionLikeText_mapsToGeneric() {
        expect(R.string.error_unexpected_generic, "java.lang.IllegalStateException: x")
        expect(R.string.error_unexpected_generic, "kotlinx.serialization.SerializationException: bad")
        expect(R.string.error_unexpected_generic, "IllegalStateException: x")
    }

    @Test
    fun normalText_unchanged() {
        val same = listOf(
            "Error de red. Comprueba tu conexión e inténtalo de nuevo.",
            "No hay mensajes",
            "Hola, ¿qué tal?",
            "Error: no se pudo guardar",
            "Contraseña incorrecta",
        )
        same.forEach { assertEquals(it, localizeServerMessage(it)) }
        assertEquals(AppText.string(R.string.server_msg_room_not_found), localizeServerMessage("房间不存在"))
        assertNull(localizeServerMessage(null))
        assertNull(localizeSystemExceptionText("No hay mensajes"))
    }

    @Test
    fun cjkUi_keepsEnglishRaw() {
        AppText.cjkUiOverride = true
        val raw = "Unable to resolve host \"x\": No address associated with hostname"
        assertEquals(raw, localizeServerMessage(raw))
    }
}
