package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.auth.HttpAuthRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertThrows
import org.junit.Assert.assertTrue
import org.junit.Test

class HttpAuthRemoteDataSourceTest {
    @Test
    fun authenticationIncludesProvidedDeviceMetadataWithoutHardwareIdentifier() = runTest {
        val registerTransport = RecordingTransport(HttpResponse(200, """{"id":"user-1","username":"tester"}"""))
        HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), registerTransport), "Xiaomi 23013RK75C", "android")
            .register("tester", "password1", "Tester")
        val loginTransport = RecordingTransport(HttpResponse(200,
            """{"token":"access","refresh_token":"refresh","user":{"id":"user-1","username":"tester"}}"""))
        HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), loginTransport), "Xiaomi 23013RK75C", "android")
            .login("tester", "password1")
        listOf(registerTransport, loginTransport).forEach { transport ->
            val body = kotlinx.serialization.json.Json.parseToJsonElement(requireNotNull(transport.lastRequest.body))
                as kotlinx.serialization.json.JsonObject
            assertEquals(kotlinx.serialization.json.JsonPrimitive("Xiaomi 23013RK75C"), body["device_name"])
            assertEquals(kotlinx.serialization.json.JsonPrimitive("android"), body["platform"])
            assertTrue(!body.containsKey("device_id"))
        }
    }

    @Test
    fun register_postsAccountPayload() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"id":"user-tester","username":"tester","nickname":"Tester","status":"active"}""",
                    ),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val user = dataSource.register("tester", "password1", "Tester")

            assertEquals("Tester", user.nickname)
            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/auth/register", transport.lastRequest.url)
            assertEquals("""{"username":"tester","password":"password1","nickname":"Tester"}""", transport.lastRequest.body)
        }

    @Test
    fun login_decodesTokenPairAndUser() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"token":"access","refresh_token":"refresh","user":{"id":"user-tester","username":"tester","nickname":"Tester"}}""",
                    ),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val session = dataSource.login("tester", "password1").toDomain()

            assertEquals("access", session.tokens.accessToken)
            assertEquals("refresh", session.tokens.refreshToken)
            assertEquals("Tester", session.user.displayName)
            assertEquals("http://10.0.2.2:8010/auth/login", transport.lastRequest.url)
        }

    @Test
    fun me_sendsBearerToken() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"id":"user-me","username":"me","nickname":"Me"}"""),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val user = dataSource.me("access-token").toDomain()

            assertEquals("Me", user.displayName)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("http://10.0.2.2:8010/auth/me", transport.lastRequest.url)
        }

    @Test
    fun refresh_postsRefreshToken() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """{"token":"access-2","refresh_token":"refresh-2","user":{"id":"user-me","username":"me"}}""",
                    ),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val session = dataSource.refresh("refresh-1").toDomain()

            assertEquals("access-2", session.tokens.accessToken)
            assertEquals("""{"refresh_token":"refresh-1"}""", transport.lastRequest.body)
        }

    @Test
    fun updateProfile_patchesNicknameWithBearerToken() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"id":"user-me","username":"me","nickname":"新昵称"}"""),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val user = dataSource.updateProfile("access-token", "新昵称")

            assertEquals("新昵称", user.nickname)
            assertEquals(HTTPMethod.PATCH, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/users/me", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("""{"nickname":"新昵称"}""", transport.lastRequest.body)
        }

    @Test
    fun changePassword_postsPasswordsWithBearerToken() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true,"message":"ok"}"""))
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.changePassword("access-token", "password1", "newpass2")

            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/users/me/password", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("""{"old_password":"password1","new_password":"newpass2"}""", transport.lastRequest.body)
        }

    @Test
    fun deactivate_deletesAccountWithBearerToken() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"success":true,"message":"Account deactivated"}"""),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val message = dataSource.deactivate("access-token")

            assertEquals("Account deactivated", message)
            assertEquals(HTTPMethod.DELETE, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/users/me", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals(null, transport.lastRequest.body)
        }

    @Test
    fun listAuthDevices_getsBearerTokenAndDecodesDevices() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {"deviceId":"d1","deviceName":"Pixel 8 Pro","platform":"android","lastSeenAt":"2026-08-10T08:00:00Z","createdAt":"2026-08-10T08:00:00Z","revokedAt":null,"isCurrent":true},
                          {"deviceId":"d2","deviceName":"Mi MIX 2S","platform":"android","lastSeenAt":"2026-08-10T07:00:00Z","createdAt":"2026-08-10T07:00:00Z","revokedAt":null,"isCurrent":false}
                        ]
                        """.trimIndent(),
                    ),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val devices = dataSource.listAuthDevices("access-token")

            assertEquals(2, devices.size)
            assertEquals("d1", devices[0].deviceId)
            assertEquals("Pixel 8 Pro", devices[0].deviceName)
            assertTrue(devices[0].isCurrent)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("http://10.0.2.2:8010/auth/devices", transport.lastRequest.url)
        }

    @Test
    fun revokeAuthDevice_postsDeviceWithBearerToken() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(200, """{"success":true,"message":"ok"}"""),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.revokeAuthDevice("access-token", "device-1")

            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/auth/devices/device-1/revoke", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals(null, transport.lastRequest.body)
        }

    @Test
    fun revokeAuthDevice_throwsWhenServerRejects() {
        val transport =
            RecordingTransport(
                HttpResponse(404, """{"message":"设备不存在或已撤销"}"""),
            )
        val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

        val error =
            assertThrows(com.redcode.im.androidapp.network.NetworkFailure::class.java) {
                kotlinx.coroutines.runBlocking {
                    dataSource.revokeAuthDevice("access-token", "missing")
                }
            }

        assertEquals(404, error.statusCode)
        assertEquals("设备不存在或已撤销", error.message)
    }

    @Test
    fun loginHistory_getsBearerTokenAndDecodesRecords() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {
                            "id":"log-1",
                            "user_id":"user-1",
                            "ip_address":"203.0.113.10",
                            "user_agent":null,
                            "login_method":"password",
                            "login_at":"2026-08-10T08:00:00Z",
                            "logout_at":null,
                            "session_duration":null,
                            "success":true,
                            "failure_reason":null,
                            "device_info":{"platform":"android","device_name":"Pixel 8 Pro","os_version":"15"},
                            "location_info":null
                          }
                        ]
                        """.trimIndent(),
                    ),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val records = dataSource.loginHistory("access-token", "user-1")

            assertEquals(1, records.size)
            assertEquals("Pixel 8 Pro", records.single().toDomain().deviceName)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("http://10.0.2.2:8010/users/user-1/activity/login-history?limit=50", transport.lastRequest.url)
        }

    @Test
    fun updateAvatar_directUploadsCommitsAndReloadsUser() =
        runTest {
            val transport =
                SequencedTransport(
                    HttpResponse(
                        200,
                        """{"success":true,"key":"avatars/user-me/a.png","signature":{"url":"https://storage.test/bucket/a.png","method":"PUT","headers":{"x-amz-meta-test":"1"},"key":"avatars/user-me/a.png"}}""",
                    ),
                    HttpResponse(200, ""),
                    HttpResponse(200, """{"success":true,"message":"ok"}"""),
                    HttpResponse(200, """{"id":"user-me","username":"me","nickname":"Me","avatar_object_key":"avatars/user-me/a.png"}"""),
                )
            val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
            val bytes = byteArrayOf(1, 2, 3)

            val user = dataSource.updateAvatar("access-token", bytes, "image/png")

            assertEquals("avatars/user-me/a.png", user.avatarObjectKey)
            assertEquals("http://10.0.2.2:8010/users/me/avatar/direct-upload", transport.requests[0].url)
            assertEquals("https://storage.test/bucket/a.png", transport.requests[1].url)
            assertEquals(bytes.toList(), transport.requests[1].bodyBytes?.toList())
            assertEquals("1", transport.requests[1].headers["x-amz-meta-test"])
            assertEquals("http://10.0.2.2:8010/users/me/avatar/commit", transport.requests[2].url)
            assertEquals("http://10.0.2.2:8010/auth/me", transport.requests[3].url)
        }

    @Test
    fun updateAvatar_rejectsUnsupportedUploadMethod() {
        val transport =
            SequencedTransport(
                HttpResponse(
                    200,
                    """{"success":true,"key":"avatars/user-me/a.png","signature":{"url":"https://storage.test/bucket/a.png","method":"POST"}}""",
                ),
            )
        val dataSource = HttpAuthRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

        val error =
            assertThrows(IllegalArgumentException::class.java) {
                kotlinx.coroutines.runBlocking {
                    dataSource.updateAvatar("access-token", byteArrayOf(1), "image/png")
                }
            }

        assertEquals("头像上传方法不受支持", error.message)
        assertEquals(1, transport.requests.size)
    }

    private class SequencedTransport(vararg responses: HttpResponse) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
