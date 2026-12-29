package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.qr.HttpQRRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import java.time.Instant
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class HttpQRRemoteDataSourceTest {
    @Test
    fun createSession_postsEmptyBodyWithoutAuth() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"qrId":"11111111-1111-4111-8111-111111111111","expiresAt":"2026-08-10T08:00:00Z"}""",
                    ),
                )
            val dataSource = HttpQRRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val session = dataSource.createSession()

            assertEquals("11111111-1111-4111-8111-111111111111", session.qrId)
            assertEquals(Instant.parse("2026-08-10T08:00:00Z"), session.expiresAt)
            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/auth/qr/sessions", transport.lastRequest.url)
            assertEquals("{}", transport.lastRequest.body)
            assertNull(transport.lastRequest.headers["Authorization"])
        }

    @Test
    fun sessionStatus_getsSessionWithoutAuth() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"status":"pending","loginCode":null}"""),
                )
            val dataSource = HttpQRRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val status = dataSource.sessionStatus("11111111-1111-4111-8111-111111111111")

            assertEquals(com.redcode.im.androidapp.data.qr.QrSessionStatus.Pending, status.status)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals(
                "http://10.0.2.2:8010/auth/qr/sessions/11111111-1111-4111-8111-111111111111",
                transport.lastRequest.url,
            )
            assertNull(transport.lastRequest.headers["Authorization"])
        }

    @Test
    fun cancel_postsSessionWithoutAuth() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true}"""))
            val dataSource = HttpQRRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.cancel("11111111-1111-4111-8111-111111111111")

            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals(
                "http://10.0.2.2:8010/auth/qr/sessions/11111111-1111-4111-8111-111111111111/cancel",
                transport.lastRequest.url,
            )
            assertEquals("{}", transport.lastRequest.body)
            assertNull(transport.lastRequest.headers["Authorization"])
        }

    @Test
    fun confirm_postsDeviceWithBearerToken() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true}"""))
            val dataSource = HttpQRRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.confirm(
                token = "access-token",
                qrId = "11111111-1111-4111-8111-111111111111",
                deviceName = "Pixel 8 Pro",
                platform = "android",
            )

            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals(
                "http://10.0.2.2:8010/auth/qr/sessions/11111111-1111-4111-8111-111111111111/confirm",
                transport.lastRequest.url,
            )
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("""{"device_name":"Pixel 8 Pro","platform":"android"}""", transport.lastRequest.body)
        }
}
