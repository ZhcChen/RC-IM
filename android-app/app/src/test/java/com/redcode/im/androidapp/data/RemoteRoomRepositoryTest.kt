package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.AttachmentUploadPayload
import com.redcode.im.androidapp.core.model.GroupInvitationStatus
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.rooms.BackendGroupJoinRequest
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.data.rooms.RemoteRoomRepository
import com.redcode.im.androidapp.data.rooms.RoomAPIEndpoint
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class RemoteRoomRepositoryTest {
    @Test
    fun banMemberPostsUserIdToBansEndpointAndDropsMemberLocally() = runTest {
        val transport = QueueTransport(
            HttpResponse(200, """[{"user_id":"u1","username":"alice","role":"member"},{"user_id":"u2","username":"bob","role":"member"}]"""),
            HttpResponse(204, ""),
        )
        val repository = repository(transport)
        repository.refreshMembers("room-1")
        repository.banMember("room-1", "u2", reason = "spam", durationDays = 7)

        val request = transport.requests.last()
        assertEquals(HTTPMethod.POST, request.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/bans", request.url)
        assertTrue(request.body!!.contains("\"user_id\":\"u2\""))
        assertTrue(request.body!!.contains("\"reason\":\"spam\""))
        assertTrue(request.body!!.contains("\"duration_days\":7"))
        assertEquals(listOf("u1"), repository.members("room-1").first().map { it.userId })
    }

    @Test
    fun banMemberFailureKeepsMemberAndPropagatesServerReason() = runTest {
        val transport = QueueTransport(
            HttpResponse(200, """[{"user_id":"u2","username":"bob","role":"member"}]"""),
            HttpResponse(403, """{"message":"不能封禁群主或管理员"}"""),
        )
        val repository = repository(transport)
        repository.refreshMembers("room-1")
        val failure = runCatching { repository.banMember("room-1", "u2") }.exceptionOrNull()
        assertTrue(failure is com.redcode.im.androidapp.network.NetworkFailure)
        assertEquals("不能封禁群主或管理员", failure!!.message)
        assertEquals(listOf("u2"), repository.members("room-1").first().map { it.userId })
    }

    @Test
    fun unbanMemberSendsDeleteToBanEndpoint() = runTest {
        val transport = QueueTransport(HttpResponse(204, ""))
        repository(transport).unbanMember("room-1", "u2")
        assertEquals(HTTPMethod.DELETE, transport.requests.single().method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/bans/u2", transport.requests.single().url)
    }

    @Test
    fun listBansParsesFieldsAndEncodesLimitAndCursor() = runTest {
        val transport = QueueTransport(
            HttpResponse(
                200,
                """{"bans":[
                    {"user_id":"u1","username":"alice","nickname":"Alice","avatar_url":null,"avatar_object_key":"avatars/a",
                     "banned_by":"o1","banned_by_username":"owner","banned_by_nickname":"Owner","reason":" 广告 ",
                     "banned_at":"2026-12-09T10:00:00Z","expires_at":null},
                    {"user_id":"u2","username":"bob","banned_at":"2026-12-08T10:00:00Z","expires_at":"2026-12-20T10:00:00Z","reason":"  "}
                  ],"total":7,"next_cursor":"a+b/c=","has_more":true}""",
            ),
        )
        val page = repository(transport).listBans("room-1", limit = 2, cursor = "x+y/z=")
        val request = transport.requests.single()
        assertEquals(HTTPMethod.GET, request.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/bans?limit=2&cursor=x%2By%2Fz%3D", request.url)
        assertEquals(7L, page.total)
        assertEquals("a+b/c=", page.nextCursor)
        assertTrue(page.hasMore)
        val first = page.bans[0]
        assertEquals("Alice", first.displayName)
        assertEquals("avatars/a", first.avatarObjectKey)
        assertEquals("Owner", first.bannedByDisplayName)
        assertEquals("广告", first.reason)
        assertTrue(first.isPermanent)
        assertEquals(java.time.Instant.parse("2026-12-09T10:00:00Z"), first.bannedAt)
        val second = page.bans[1]
        assertEquals("bob", second.displayName)
        assertEquals(null, second.reason)
        assertEquals(java.time.Instant.parse("2026-12-20T10:00:00Z"), second.expiresAt)
    }

    @Test
    fun listBansFirstPageOmitsCursorAndClampsLimit() = runTest {
        val transport = QueueTransport(HttpResponse(200, """{"bans":[],"total":0,"next_cursor":null,"has_more":false}"""))
        val page = repository(transport).listBans("room-1", limit = 500)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/bans?limit=100", transport.requests.single().url)
        assertTrue(page.bans.isEmpty())
        org.junit.Assert.assertFalse(page.hasMore)
    }

    @Test
    fun listBansRejectsMissingMetadataAndInvalidContinuation() = runTest {
        for (body in listOf("""{"bans":[],"total":0}""", """{"bans":[],"total":1,"has_more":true,"next_cursor":null}""")) {
            val transport = QueueTransport(HttpResponse(200, body))
            assertTrue(runCatching { repository(transport).listBans("room-1") }.isFailure)
        }
    }

    @Test
    fun listBansForbiddenPropagatesStatusCode() = runTest {
        val transport = QueueTransport(HttpResponse(403, """{"code":40301,"message":"只有群主和管理员可以查看封禁名单"}"""))
        val failure = runCatching { repository(transport).listBans("room-1") }.exceptionOrNull()
        assertTrue(failure is com.redcode.im.androidapp.network.NetworkFailure)
        assertEquals(403, (failure as com.redcode.im.androidapp.network.NetworkFailure).statusCode)
    }

    @Test
    fun unbanMemberNotBannedPropagatesNotFound() = runTest {
        val transport = QueueTransport(HttpResponse(404, """{"code":40401,"message":"该用户未被封禁"}"""))
        val failure = runCatching { repository(transport).unbanMember("room-1", "u2") }.exceptionOrNull()
        assertEquals(404, (failure as com.redcode.im.androidapp.network.NetworkFailure).statusCode)
    }

    @Test fun operationLogCursorPagePreservesMetadataAndEncodesOpaqueCursor() = runTest {
        val transport = QueueTransport(HttpResponse(200, """{"logs":[],"next_cursor":"opaque-next","has_more":true}"""))
        val page = repository(transport).listOperationLogsPage("room-1", cursor = "a+b/c=")
        assertEquals("opaque-next", page.nextCursor)
        assertTrue(page.hasMore)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/operation-logs?limit=20&cursor=a%2Bb%2Fc%3D", transport.requests.single().url)
    }

    @Test fun operationLogFirstPageOmitsOffsetAndCursorAndHonorsExplicitEnd() = runTest {
        val transport = QueueTransport(HttpResponse(200, """{"logs":[],"next_cursor":null,"has_more":false}"""))
        val page = repository(transport).listOperationLogsPage("room-1")
        assertEquals("http://10.0.2.2:8010/rooms/room-1/operation-logs?limit=20", transport.requests.single().url)
        org.junit.Assert.assertFalse(page.hasMore)
        org.junit.Assert.assertNull(page.nextCursor)
    }

    @Test fun operationLogPageRejectsMissingMetadataAndInvalidContinuation() = runTest {
        for (body in listOf("""{"logs":[],"total":40}""", """{"logs":[],"has_more":true,"next_cursor":null}""")) {
            val transport = QueueTransport(HttpResponse(200, body))
            assertTrue(runCatching { repository(transport).listOperationLogsPage("room-1") }.isFailure)
        }
    }

    @Test
    fun absentAnnouncementIsNullButOtherFailuresRemainErrors() = runTest {
        val absent = QueueTransport(HttpResponse(404, """{"message":"群公告不存在"}"""))
        org.junit.Assert.assertNull(repository(absent).fetchAnnouncement("room-1"))

        listOf(
            404 to "房间不存在",
            403 to "群公告不存在",
            403 to "没有权限",
            500 to "群公告不存在",
            502 to "服务不可用",
        ).forEach { (status, message) ->
            val transport = QueueTransport(HttpResponse(status, """{"message":"$message"}"""))
            val failure = runCatching { repository(transport).fetchAnnouncement("room-1") }.exceptionOrNull()
            assertTrue("$status/$message must remain a failure", failure is com.redcode.im.androidapp.network.NetworkFailure)
            assertEquals(status, (failure as com.redcode.im.androidapp.network.NetworkFailure).statusCode)
            assertEquals(message, failure.message)
        }
    }

    @Test
    fun reviewingJoinRequestUsesBackendApprovalEnum() = runTest {
        val transport = QueueTransport(HttpResponse(200,
            """{"request":{"id":"request-1","room_id":"room-1","applicant_id":"user-c","message":null,"status":1,"reviewer_id":"user-owner"}}"""))
        val result = repository(transport).reviewJoinRequest("room-1", "request-1", "approved")
        assertEquals(com.redcode.im.androidapp.core.model.JoinRequestStatus.Approved, result.status)
        assertEquals(HTTPMethod.PATCH, transport.requests.single().method)
        assertTrue(transport.requests.single().body!!.contains("\"status\":\"approved\""))
    }
    @Test
    fun ruleEditAndOrderAreSentTogetherUsingPatch() = runTest {
        val transport = QueueTransport(HttpResponse(200,
            """{"rule":{"id":"rule-1","room_id":"room-1","title":"Changed","content":"Edited","creator_id":"user-me","order_index":7,"is_active":true}}"""))
        val rule = repository(transport).updateRule("room-1", "rule-1", title = " Changed ", content = " Edited ", orderIndex = 7)
        assertEquals(7, rule.orderIndex)
        assertEquals(HTTPMethod.PATCH, transport.requests.single().method)
        assertTrue(transport.requests.single().body!!.contains("\"order_index\":7"))
        assertTrue(transport.requests.single().body!!.contains("\"title\":\"Changed\""))
    }

    @Test
    fun operationLogPaginationParametersReachHttpRequest() = runTest {
        val transport = QueueTransport(HttpResponse(200, """{"logs":[],"total":40}"""))
        repository(transport).listOperationLogs("room-1", limit = 20, offset = 20)

        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/operation-logs?limit=20&offset=20",
            transport.requests.single().url,
        )
    }

    @Test
    fun transferOwnerUsesWriteResponseWithoutPostWriteRoomRead() = runTest {
        val roomJson = """{"room":{"id":"room-1","name":"Launch","room_type":"group","owner_id":"user-me"}}"""
        val requests = mutableListOf<HttpRequest>()
        var roomReads = 0
        val transport = object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                requests += request
                return when {
                    request.url.endsWith("/rooms/room-1/transfer") -> HttpResponse(200, """{"room_id":"room-1","owner_id":"user-b"}""")
                    request.url.endsWith("/rooms/room-1") -> {
                        roomReads++
                        if (roomReads == 1) HttpResponse(200, roomJson) else HttpResponse(503, "read failed")
                    }
                    else -> error("Unexpected request: ${request.url}")
                }
            }
        }

        val transferred = repository(transport).transferOwner("room-1", "user-b")

        assertEquals("user-b", transferred.ownerId)
        assertEquals(2, requests.size)
        assertEquals(HTTPMethod.GET, requests[0].method)
        assertEquals(HTTPMethod.POST, requests[1].method)
        assertEquals(1, roomReads)
    }

    @Test
    fun roomEndpoint_buildsManagementPathsAndQueries() {
        val environment = RedCodeEnvironment.localEmulator()

        assertEquals("http://10.0.2.2:8010/rooms", RoomAPIEndpoint.createRoom.url(environment))
        assertEquals(HTTPMethod.POST, RoomAPIEndpoint.createRoom.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1", RoomAPIEndpoint.room("room-1").url(environment))
        assertEquals(HTTPMethod.PATCH, RoomAPIEndpoint.room("room-1", HTTPMethod.PATCH).method)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/members/add", RoomAPIEndpoint.addMembers("room-1").url(environment))
        assertEquals("http://10.0.2.2:8010/rooms/room-1/admins/admin-1", RoomAPIEndpoint.admin("room-1", "admin-1").url(environment))
        assertEquals(
            "http://10.0.2.2:8010/rooms/room-1/operation-logs?limit=100&offset=0",
            RoomAPIEndpoint.operationLogs("room-1", limit = 999, offset = -1).url(environment),
        )
    }

    @Test
    fun createGroupAndRefreshDetails_useRemoteContracts() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {"room":{"id":"room-1","name":"Android Group","room_type":"group","description":"desc","avatar_object_key":"room_avatars/room-1/a.png","owner_id":"user-me","created_at":"2026-07-05T00:00:00Z","updated_at":"2026-07-05T00:00:01Z"}}
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        [
                          {"user_id":"user-me","username":"me","role":"owner","joined_at":"2026-07-05T00:00:00Z"},
                          {"user_id":"user-b","username":"bob","nickname":"Bob","avatar_object_key":"avatars/user-b/b.png","role":"member","joined_at":"2026-07-05T00:00:00Z"}
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {"settings":{"room_id":"room-1","join_approval_required":false,"member_can_invite":true,"member_can_add_friends":true,"require_admin_to_add_friends":false,"max_members":500,"global_mute_enabled":false}}
                        """.trimIndent(),
                    ),
                )
            val repository = repository(transport)

            val room = repository.createGroup(" Android Group ", " desc ", listOf("user-b", "user-b"))
            val members = repository.refreshMembers(room.id)
            val settings = repository.fetchGroupSettings(room.id)

            assertEquals("room-1", room.id)
            assertEquals("room_avatars/room-1/a.png", room.avatarObjectKey)
            assertEquals("Android Group", repository.rooms.first().single().name)
            assertEquals(listOf("user-me", "user-b"), members.map { it.userId })
            assertEquals("Bob", members[1].displayName)
            assertEquals("avatars/user-b/b.png", members[1].avatarObjectKey)
            assertEquals(500, settings.settings.maxMembers)
            assertEquals("Bearer access-token", transport.requests.first().headers["Authorization"])
            assertEquals("""{"name":"Android Group","description":"desc","room_type":"group","member_ids":["user-b"]}""", transport.requests.first().body)
        }

    @Test
    fun updateMembersSettingsAdminsMutesRulesAndLogs_callExpectedEndpoints() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(200, """{"room":{"id":"room-1","name":"Renamed","room_type":"group","description":"updated"}}"""),
                    HttpResponse(200, """{"added_user_ids":["user-c"],"skipped_user_ids":[]}"""),
                    HttpResponse(200, """[{"user_id":"user-c","username":"cici","role":"member"}]"""),
                    HttpResponse(200, """{"settings":{"room_id":"room-1","join_approval_required":true,"member_can_invite":true,"member_can_add_friends":true,"require_admin_to_add_friends":false,"max_members":500,"global_mute_enabled":false}}"""),
                    HttpResponse(200, """{"settings":{"room_id":"room-1","join_approval_required":true,"member_can_invite":true,"member_can_add_friends":true,"require_admin_to_add_friends":false,"max_members":500,"global_mute_enabled":true,"global_mute_reason":"smoke"}}"""),
                    HttpResponse(200, """{}"""),
                    HttpResponse(200, """{"admin":{"id":"admin-row","room_id":"room-1","admin_id":"user-c","appointed_by":"user-me","role":"admin","permissions":[]}}"""),
                    HttpResponse(204, ""),
                    HttpResponse(200, """{"mute":{"id":"mute-1","room_id":"room-1","user_id":"user-c","muted_by":"user-me","reason":"test","mute_duration_hours":1,"is_active":true}}"""),
                    HttpResponse(204, ""),
                    HttpResponse(200, """{"rule":{"id":"rule-1","room_id":"room-1","title":"Rule","content":"Content","creator_id":"user-me","order_index":0,"is_active":true}}"""),
                    HttpResponse(200, """{"rule":{"id":"rule-1","room_id":"room-1","title":"Rule","content":"Content","creator_id":"user-me","order_index":0,"is_active":false}}"""),
                    HttpResponse(204, ""),
                    HttpResponse(200, """{"logs":[{"id":"log-1","room_id":"room-1","operator_id":"user-me","operation_type":"create_rule"}],"total":1}"""),
                )
            val repository = repository(transport)

            val renamed = repository.updateRoom("room-1", name = "Renamed", description = "updated")
            val addResult = repository.addMembers("room-1", listOf("user-c"))
            val settings = repository.updateGroupSettings("room-1", joinApprovalRequired = true)
            val mutedSettings = repository.updateGlobalMute("room-1", enabled = true, reason = "smoke", durationMinutes = 30)
            repository.setRoomPinned("room-1", true)
            val admin = repository.appointAdmin("room-1", "user-c")
            repository.removeAdmin("room-1", "user-c")
            val mute = repository.muteUser("room-1", "user-c", reason = "test", muteDurationHours = 1)
            repository.unmuteUser("room-1", "user-c")
            val rule = repository.createRule("room-1", "Rule", "Content")
            val inactive = repository.updateRule("room-1", "rule-1", isActive = false)
            repository.deleteRule("room-1", "rule-1")
            val logs = repository.listOperationLogs("room-1")

            assertEquals("Renamed", renamed.name)
            assertEquals(listOf("user-c"), addResult.addedUserIds)
            assertEquals(true, settings.settings.joinApprovalRequired)
            assertEquals(true, mutedSettings.settings.globalMuteEnabled)
            assertEquals("user-c", admin.adminId)
            assertEquals("user-c", mute.userId)
            assertEquals("Rule", rule.title)
            assertEquals(false, inactive.isActive)
            assertEquals("create_rule", logs.single().operationType)
            assertEquals(HTTPMethod.PATCH, transport.requests[0].method)
            assertEquals("""{"name":"Renamed","description":"updated"}""", transport.requests[0].body)
            assertEquals("""{"user_id":"user-c","role":"admin"}""", transport.requests[6].body)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/admins/user-c", transport.requests[7].url)
        }

    @Test
    fun backendJoinRequest_mapsNumericAndStringStatuses() {
        val approved =
            BackendGroupJoinRequest(
                id = "req-1",
                roomId = "room-1",
                applicantId = "user-a",
                status = kotlinx.serialization.json.JsonPrimitive(1),
            ).toDomain()
        val rejected =
            BackendGroupJoinRequest(
                id = "req-2",
                roomId = "room-1",
                applicantId = "user-a",
                status = kotlinx.serialization.json.JsonPrimitive("rejected"),
            ).toDomain()

        assertEquals(com.redcode.im.androidapp.core.model.JoinRequestStatus.Approved, approved.status)
        assertEquals(com.redcode.im.androidapp.core.model.JoinRequestStatus.Rejected, rejected.status)
    }

    @Test
    fun groupDirectoryInvitationsAndFavorite_callExpectedEndpoints() =
        runTest {
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        [
                          {"room_id":"room-1","name":"Launch","description":"desc","avatar_url":"https://cdn/room.png","avatar_object_key":"room_avatars/room-1/a.png","member_count":3,"is_favorited":true,"favorited_at":"2026-08-10T08:00:00Z"}
                        ]
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {"invitations":[{"id":"inv-1","room_id":"room-1","room_name":"Launch","inviter_id":"user-a","inviter_name":"Alice","invitee_id":"user-me","message":"join","status":0,"invited_at":"2026-08-10T08:00:00Z","expires_at":"2026-08-17T08:00:00Z"}]}
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {"invitations":[{"id":"inv-2","room_id":"room-1","inviter_id":"user-me","invitee_id":"user-b","message":"hello","status":1,"invited_at":"2026-08-10T08:00:00Z","expires_at":"2026-08-17T08:00:00Z"}]}
                        """.trimIndent(),
                    ),
                    HttpResponse(204, ""),
                    HttpResponse(200, "[]"),
                    HttpResponse(200, """{"room_id":"room-1","is_favorited":false,"favorited_at":null}"""),
                    HttpResponse(200, """{"room_id":"room-1","is_favorited":true,"favorited_at":"2026-08-10T09:00:00Z"}"""),
                )
            val repository = repository(transport)

            val directory = repository.refreshGroupDirectory()
            val invitations = repository.listReceivedInvitations(status = "pending")
            val created = repository.createInvitations("room-1", listOf("user-b"), "hello")
            repository.respondToInvitation("room-1", "inv-1", accepted = true)
            val unfavorited = repository.setDirectoryFavorite("room-1", favorited = false)
            val favorited = repository.setDirectoryFavorite("room-1", favorited = true)

            assertEquals("room-1", directory.single().id)
            assertEquals(3, directory.single().memberCount)
            assertEquals(true, directory.single().isFavorited)
            assertEquals(GroupInvitationStatus.Pending, invitations.single().status)
            assertEquals("Alice", invitations.single().inviterName)
            assertEquals(GroupInvitationStatus.Accepted, created.single().status)
            assertEquals(false, unfavorited)
            assertEquals(true, favorited)

            assertEquals("http://10.0.2.2:8010/groups/directory", transport.requests[0].url)
            assertEquals("http://10.0.2.2:8010/group-invitations?status=pending", transport.requests[1].url)
            assertEquals("Bearer access-token", transport.requests[0].headers["Authorization"])
            assertEquals("""{"user_ids":["user-b"],"message":"hello"}""", transport.requests[2].body)
            assertEquals("""{"status":"accepted"}""", transport.requests[3].body)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/invitations/inv-1/respond", transport.requests[3].url)
            assertEquals(HTTPMethod.GET, transport.requests[4].method)
            assertEquals("http://10.0.2.2:8010/rooms", transport.requests[4].url)
            assertEquals(HTTPMethod.DELETE, transport.requests[5].method)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/directory-favorite", transport.requests[5].url)
            assertEquals(HTTPMethod.POST, transport.requests[6].method)
        }

    @Test
    fun announcementAvatarAndTransfer_callExpectedEndpoints() =
        runTest {
            val roomJson =
                """
                {"room":{"id":"room-1","name":"Launch","room_type":"group","description":"desc","avatar_object_key":"room_avatars/room-1/a.png","owner_id":"user-me","created_at":"2026-08-10T08:00:00Z","updated_at":"2026-08-10T08:00:01Z"}}
                """.trimIndent()
            val transport =
                QueueTransport(
                    HttpResponse(
                        200,
                        """
                        {"roomId":"room-1","content":"first","createdBy":"user-me","updatedBy":"user-me","createdAt":"2026-08-10T08:00:00Z","updatedAt":"2026-08-10T08:00:00Z"}
                        """.trimIndent(),
                    ),
                    HttpResponse(
                        200,
                        """
                        {"roomId":"room-1","content":"second","createdBy":"user-me","updatedBy":"user-me","createdAt":"2026-08-10T08:00:00Z","updatedAt":"2026-08-10T08:01:00Z"}
                        """.trimIndent(),
                    ),
                    HttpResponse(204, ""),
                    HttpResponse(
                        200,
                        """
                        {"success":true,"message":"ok","key":"room_avatars/room-1/a.png","signature":{"url":"https://rustfs.example/upload/a.png","method":"PUT","headers":{"x-amz-date":"20260810T000000Z"},"key":"room_avatars/room-1/a.png"}}
                        """.trimIndent(),
                    ),
                    HttpResponse(200, ""),
                    HttpResponse(200, """{"success":true,"message":"ok","avatar_url":"https://cdn/room.png"}"""),
                    HttpResponse(200, roomJson),
                    HttpResponse(200, """{"room_id":"room-1","owner_id":"user-b"}"""),
                )
            val repository = repository(transport)

            val first = repository.fetchAnnouncement("room-1")
            val second = repository.updateAnnouncement("room-1", " second ")
            repository.deleteAnnouncement("room-1")
            val room =
                repository.uploadRoomAvatar(
                    "room-1",
                    AttachmentUploadPayload(
                        bytes = "avatar".encodeToByteArray(),
                        fileName = "a.png",
                        mime = "image/png",
                        size = 6,
                    ),
                )
            val transferred = repository.transferOwner("room-1", "user-b")

            assertEquals("first", requireNotNull(first).content)
            assertEquals("second", second.content)
            assertEquals("https://cdn/room.png", room.avatarUrl)
            assertEquals("user-b", transferred.ownerId)

            assertEquals("http://10.0.2.2:8010/rooms/room-1/announcement", transport.requests[0].url)
            assertEquals(HTTPMethod.PUT, transport.requests[1].method)
            assertEquals("""{"content":"second"}""", transport.requests[1].body)
            assertEquals(HTTPMethod.DELETE, transport.requests[2].method)
            assertEquals("""{"filename":"a.png","content_type":"image/png","file_size":6}""", transport.requests[3].body)
            assertEquals("https://rustfs.example/upload/a.png", transport.requests[4].url)
            assertEquals("""{"key":"room_avatars/room-1/a.png"}""", transport.requests[5].body)
            assertEquals("""{"new_owner_id":"user-b"}""", transport.requests[7].body)
            assertEquals("http://10.0.2.2:8010/rooms/room-1/transfer", transport.requests[7].url)
            assertEquals("Bearer access-token", transport.requests[7].headers["Authorization"])
        }

    @Test
    fun missingToken_rejectsRemoteRoomOperations() =
        runTest {
            val repository =
                RemoteRoomRepository(
                    remoteDataSource = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), QueueTransport())),
                    session = MutableStateFlow(null),
                )

            assertTrue(runCatching { repository.refreshRooms() }.exceptionOrNull() is IllegalStateException)
        }

    private fun repository(transport: HttpTransport): RemoteRoomRepository =
        RemoteRoomRepository(
            remoteDataSource = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = MutableStateFlow(session()),
        )

    private fun session(): AuthSession =
        AuthSession(
            user = AuthUser(id = "user-me", accountName = "me", displayName = "Me"),
            tokens = TokenPair(accessToken = "access-token", refreshToken = "refresh-token"),
        )

    private class QueueTransport(
        vararg responses: HttpResponse,
    ) : HttpTransport {
        private val responses = ArrayDeque(responses.toList())
        val requests = mutableListOf<HttpRequest>()

        override suspend fun execute(request: HttpRequest): HttpResponse {
            requests += request
            return responses.removeFirst()
        }
    }
}
