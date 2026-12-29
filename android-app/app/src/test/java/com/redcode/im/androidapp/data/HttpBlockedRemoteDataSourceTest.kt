package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.data.blocked.HttpBlockedRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

class HttpBlockedRemoteDataSourceTest {
    @Test
    fun listBlocked_getsBearerTokenAndDecodesUsers() =
        runTest {
            val transport =
                RecordingTransport(
                    HttpResponse(
                        200,
                        """
                        {
                            "items": [
                            {
                              "userId": "user-1",
                              "username": "pixel8",
                              "nickname": "Pixel 8 Pro",
                              "avatarUrl": null,
                              "signature": null,
                              "blockedAt": "2026-08-10T08:00:00Z"
                            }
                          ],
                          "total": 1
                        }
                        """.trimIndent(),
                    ),
                )
            val dataSource = HttpBlockedRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            val users = dataSource.listBlocked("access-token")

            assertEquals(1, users.size)
            assertEquals("Pixel 8 Pro", users.single().toDomain().displayName)
            assertEquals(HTTPMethod.GET, transport.lastRequest.method)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("http://10.0.2.2:8010/users/blocked?limit=50", transport.lastRequest.url)
        }

    @Test
    fun blockUser_postsUserIdWithBearerToken() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true}"""))
            val dataSource = HttpBlockedRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.blockUser("access-token", "user-2")

            assertEquals(HTTPMethod.POST, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/users/blocked", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
            assertEquals("""{"user_id":"user-2"}""", transport.lastRequest.body)
        }

    @Test
    fun unblockUser_deletesUserIdWithBearerToken() =
        runTest {
            val transport = RecordingTransport(HttpResponse(200, """{"success":true}"""))
            val dataSource = HttpBlockedRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))

            dataSource.unblockUser("access-token", "user-2")

            assertEquals(HTTPMethod.DELETE, transport.lastRequest.method)
            assertEquals("http://10.0.2.2:8010/users/blocked/user-2", transport.lastRequest.url)
            assertEquals("Bearer access-token", transport.lastRequest.headers["Authorization"])
        }
}
