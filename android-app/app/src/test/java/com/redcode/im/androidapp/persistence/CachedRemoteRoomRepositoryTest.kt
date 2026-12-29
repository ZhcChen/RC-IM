package com.redcode.im.androidapp.persistence

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.AuthSession
import com.redcode.im.androidapp.core.model.AuthUser
import com.redcode.im.androidapp.core.model.TokenPair
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.emptyFlow
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Test

class CachedRemoteRoomRepositoryTest {
    @Test fun logPagePreservesCursorMetadataThroughCachedRepository() = runTest {
        val requests = mutableListOf<HttpRequest>()
        val transport = object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                requests += request
                return HttpResponse(200, """{"logs":[{"id":"log-1","room_id":"room-1","operator_id":"owner","operation_type":"create_rule"}],"next_cursor":"next","has_more":true}""")
            }
        }
        val repository = CachedRemoteRoomRepository(
            remoteDataSource = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
            session = MutableStateFlow(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access-token", "refresh-token"))),
            localRepository = RoomGroupRepository(EmptyRoomDao()),
        )
        val page = repository.listOperationLogsPage("room-1", cursor = "previous")
        assertEquals("log-1", page.logs.single().id)
        assertEquals("next", page.nextCursor)
        assertEquals(true, page.hasMore)
        assertEquals("http://10.0.2.2:8010/rooms/room-1/operation-logs?limit=20&cursor=previous", requests.single().url)
    }

    @Test
    fun transferWithCacheMissReadsBeforeWriteAndDoesNotReadAfterSuccess() = runTest {
        val requests = mutableListOf<HttpRequest>()
        var roomReads = 0
        val transport = object : HttpTransport {
            override suspend fun execute(request: HttpRequest): HttpResponse {
                requests += request
                return when {
                    request.url.endsWith("/rooms/room-1/transfer") ->
                        HttpResponse(200, """{"room_id":"room-1","owner_id":"user-b"}""")
                    request.url.endsWith("/rooms/room-1") -> {
                        roomReads++
                        if (roomReads == 1) {
                            HttpResponse(200, """{"room":{"id":"room-1","name":"Launch","owner_id":"user-me"}}""")
                        } else {
                            HttpResponse(503, "read failed")
                        }
                    }
                    else -> error("Unexpected request: ${request.url}")
                }
            }
        }
        val local = RoomGroupRepository(EmptyRoomDao())
        val remote = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        val repository =
            CachedRemoteRoomRepository(
                remoteDataSource = remote,
                session = MutableStateFlow(
                    AuthSession(
                        user = AuthUser("user-me", "me", "Me"),
                        tokens = TokenPair("access-token", "refresh-token"),
                    ),
                ),
                localRepository = local,
            )

        val transferred = repository.transferOwner("room-1", "user-b")

        assertEquals("user-b", transferred.ownerId)
        assertEquals("user-b", local.getRoom("room-1")?.ownerId)
        assertEquals(2, requests.size)
        assertEquals(HTTPMethod.GET, requests[0].method)
        assertEquals(HTTPMethod.POST, requests[1].method)
        assertEquals(1, roomReads)
    }

    /**
     * 群管理各操作经缓存仓库转发到 HTTP 数据源并更新本地缓存：请求方法与路径正确，领域对象映射正确，
     * 写操作后本地缓存（房间名、群主、头像）同步。服务端用一个按路径分流的假传输层模拟。
     */
    @Test
    fun groupManagementOperationsRoundTripThroughCache() = runTest {
        val requests = mutableListOf<HttpRequest>()
        val transport = groupApiTransport(requests)
        val local = RoomGroupRepository(EmptyRoomDao())
        val repository =
            CachedRemoteRoomRepository(
                remoteDataSource = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport)),
                session = MutableStateFlow(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access-token", "refresh-token"))),
                localRepository = local,
            )

        repository.refreshRooms()
        assertEquals("Ventas", local.getRoom("room-1")?.name)
        assertEquals("room-1", repository.createGroup("Ventas", "desc", listOf("u2")).id)
        assertEquals("room-1", repository.getRoom("room-1").id)
        assertEquals("room-1", repository.updateRoom("room-1", "Ventas", null).id)
        assertEquals(listOf("u1", "u2"), repository.refreshMembers("room-1").map { it.userId })
        assertEquals(listOf("u5"), repository.addMembers("room-1", listOf("u5", "u6")).addedUserIds)
        repository.removeMember("room-1", "u2")
        assertEquals(200, repository.fetchGroupSettings("room-1").settings.maxMembers)
        assertEquals("room-1", repository.updateGroupSettings("room-1", joinApprovalRequired = true).settings.roomId)
        assertEquals("room-1", repository.updateGlobalMute("room-1", true, "spam", 30).settings.roomId)
        repository.updateNotificationSettings("room-1", 1)
        repository.setRoomPinned("room-1", true)
        assertEquals("u2", repository.listAdmins("room-1").single().adminId)
        assertEquals("u2", repository.appointAdmin("room-1", "u2").adminId)
        repository.removeAdmin("room-1", "u2")
        assertEquals("u3", repository.listMutes("room-1").single().userId)
        assertEquals(2, repository.muteUser("room-1", "u3", "spam", 2).muteDurationHours)
        repository.unmuteUser("room-1", "u3")
        assertEquals("T", repository.listRules("room-1").single().title)
        assertEquals("T2", repository.createRule("room-1", "T2", "C2").title)
        assertEquals("T2", repository.updateRule("room-1", "r1", "T2", null, true, 1).title)
        repository.deleteRule("room-1", "r1")
        assertEquals("u4", repository.listJoinRequests("room-1").single().applicantId)
        assertEquals("room-1", repository.fetchJoinStatus("room-1").room.id)
        repository.joinGroup("room-1")
        assertEquals("j1", repository.createJoinRequest("room-1", "hola").id)
        assertEquals("j1", repository.reviewJoinRequest("room-1", "j1", "approved", null).id)
        assertEquals(0, repository.listOperationLogs("room-1", 20, 0).size)
        assertEquals("room-2", repository.refreshGroupDirectory().single().id)
        assertEquals(0, repository.listReceivedInvitations(null).size)
        assertEquals(0, repository.createInvitations("room-1", listOf("u9"), null).size)
        val submitted = repository.submitInvitations("room-1", listOf("u9"), "hola")
        assertEquals(1, submitted.pendingApprovals.size)
        assertEquals("p1", repository.listInviteApprovals("room-1", "pending").single().id)
        repository.approveInviteApproval("room-1", "p1")
        repository.rejectInviteApproval("room-1", "p1", "no")
        repository.respondToInvitation("room-1", "i1", accepted = true)
        assertEquals("Aviso", repository.fetchAnnouncement("room-1")?.content)
        assertEquals("Aviso", repository.updateAnnouncement("room-1", "Aviso").content)
        repository.deleteAnnouncement("room-1")
        val avatar = repository.uploadRoomAvatar("room-1", com.redcode.im.androidapp.core.model.AttachmentUploadPayload(bytes = byteArrayOf(1, 2, 3), fileName = "a.png", mime = "image/png"))
        assertEquals("rooms/room-1/avatar.png", avatar.avatarObjectKey)
        assertEquals("https://cdn.example/a.png", local.getRoom("room-1")?.avatarUrl)
        assertEquals(true, repository.setDirectoryFavorite("room-1", true))
        assertEquals("u2", repository.transferOwner("room-1", "u2").ownerId)
        repository.leaveRoom("room-1")
        repository.dissolveRoom("room-1")
        repository.clearLocalState()
        assertEquals(null, local.getRoom("room-1"))
        assertEquals(true, requests.any { it.method == HTTPMethod.PATCH })
        assertEquals(true, requests.any { it.url.startsWith("https://upload.example") })
    }

    private fun groupApiTransport(requests: MutableList<HttpRequest>): HttpTransport {
        val room = """{"id":"room-1","name":"Ventas","owner_id":"user-me","room_type":"group"}"""
        val universal =
            """{"room":$room,"settings":{"room_id":"room-1","max_members":200,"join_approval_required":true},"my_mute":{"is_muted":false},
              "admins":[{"id":"a1","room_id":"room-1","admin_id":"u2","appointed_by":"user-me"}],
              "admin":{"id":"a1","room_id":"room-1","admin_id":"u2","appointed_by":"user-me"},
              "mutes":[{"id":"m1","room_id":"room-1","user_id":"u3","muted_by":"user-me"}],
              "mute":{"id":"m1","room_id":"room-1","user_id":"u3","muted_by":"user-me","mute_duration_hours":2},
              "rules":[{"id":"r1","room_id":"room-1","title":"T","content":"C","creator_id":"user-me"}],
              "rule":{"id":"r1","room_id":"room-1","title":"T2","content":"C2","creator_id":"user-me"},
              "requests":[{"id":"j1","room_id":"room-1","applicant_id":"u4","status":"pending"}],
              "request":{"id":"j1","room_id":"room-1","applicant_id":"u4","status":"approved"},
              "logs":[],"invitations":[],"pending_approvals":[{"id":"p1"}],"skipped":[{"user_id":"u9","reason":"already_member"}],
              "approvals":[{"id":"p1","room_id":"room-1"}],"added_user_ids":["u5"],"skipped_user_ids":["u6"],
              "room_id":"room-1","owner_id":"u2","is_favorited":true,"content":"Aviso","created_by":"user-me","updated_by":"user-me",
              "success":true,"key":"rooms/room-1/avatar.png","signature":{"url":"https://upload.example/a","key":"rooms/room-1/avatar.png"},
              "avatar_url":"https://cdn.example/a.png","is_member":false,"join_approval_required":true,"roomId":"room-1","createdBy":"user-me","updatedBy":"user-me"}"""
        return object : HttpTransport {
                override suspend fun execute(request: HttpRequest): HttpResponse {
                    requests += request
                    val path = request.url.substringAfter("8010").substringBefore("?")
                    return when {
                        request.url.startsWith("https://upload.example") -> HttpResponse(200, "")
                        request.method == HTTPMethod.GET && path == "/rooms" -> HttpResponse(200, "[$room]")
                        request.method == HTTPMethod.GET && path.endsWith("/members") ->
                            HttpResponse(200, """[{"user_id":"u1","username":"ana","role":"owner"},{"user_id":"u2"}]""")
                        request.method == HTTPMethod.GET && path == "/groups/directory" ->
                            HttpResponse(200, """[{"room_id":"room-2","name":"Directorio","member_count":12}]""")
                        else -> HttpResponse(200, universal)
                    }
                }
            }
    }

    /** 无缓存的远端仓库：同一组群管理操作直接走 HTTP 数据源，结果只放在内存状态里。 */
    @Test
    fun remoteRoomRepositoryGroupOperationsRoundTrip() = runTest {
        val requests = mutableListOf<HttpRequest>()
        val repository =
            com.redcode.im.androidapp.data.rooms.RemoteRoomRepository(
                remoteDataSource = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), groupApiTransport(requests))),
                session = MutableStateFlow(AuthSession(AuthUser("user-me", "me", "Me"), TokenPair("access-token", "refresh-token"))),
            )
        repository.refreshRooms()
        assertEquals("room-1", repository.createGroup("Ventas", null, listOf("u2")).id)
        assertEquals("room-1", repository.getRoom("room-1").id)
        assertEquals("room-1", repository.updateRoom("room-1", "Ventas", "d").id)
        assertEquals(2, repository.refreshMembers("room-1").size)
        assertEquals(listOf("u5"), repository.addMembers("room-1", listOf("u5")).addedUserIds)
        repository.removeMember("room-1", "u2")
        assertEquals(200, repository.fetchGroupSettings("room-1").settings.maxMembers)
        assertEquals("room-1", repository.updateGroupSettings("room-1", memberCanInvite = false).settings.roomId)
        assertEquals("room-1", repository.updateGlobalMute("room-1", false, null, null).settings.roomId)
        repository.updateNotificationSettings("room-1", 2)
        repository.setRoomPinned("room-1", false)
        assertEquals(1, repository.listAdmins("room-1").size)
        assertEquals("u2", repository.appointAdmin("room-1", "u2").adminId)
        repository.removeAdmin("room-1", "u2")
        assertEquals(1, repository.listMutes("room-1").size)
        assertEquals("u3", repository.muteUser("room-1", "u3", null, null).userId)
        repository.unmuteUser("room-1", "u3")
        assertEquals(1, repository.listRules("room-1").size)
        assertEquals("T2", repository.createRule("room-1", "T2", "C2").title)
        assertEquals("T2", repository.updateRule("room-1", "r1", null, "C3", null, null).title)
        repository.deleteRule("room-1", "r1")
        assertEquals(1, repository.listJoinRequests("room-1").size)
        assertEquals("j1", repository.createJoinRequest("room-1", null).id)
        assertEquals("j1", repository.reviewJoinRequest("room-1", "j1", "rejected", "no").id)
        assertEquals("room-2", repository.refreshGroupDirectory().single().id)
        assertEquals(0, repository.createInvitations("room-1", listOf("u9"), null).size)
        assertEquals(1, repository.submitInvitations("room-1", listOf("u9"), null).pendingApprovals.size)
        assertEquals("p1", repository.listInviteApprovals("room-1", "pending").single().id)
        assertEquals("Aviso", repository.fetchAnnouncement("room-1")?.content)
        assertEquals("Aviso", repository.updateAnnouncement("room-1", "Aviso").content)
        repository.deleteAnnouncement("room-1")
        assertEquals(true, repository.setDirectoryFavorite("room-1", true))
        assertEquals("u2", repository.transferOwner("room-1", "u2").ownerId)
        repository.leaveRoom("room-1")
        repository.dissolveRoom("room-1")
        repository.clearLocalState()
        assertEquals(true, requests.size > 30)
    }

    /** 纯本地群仓库（离线 / 内存演示用）：建群、改名、加人、改群设置只写本地缓存。 */
    @Test
    fun localGroupRepositoryCreatesAndUpdatesInCache() = runTest {
        val local = RoomGroupRepository(EmptyRoomDao())
        val created = local.createGroup("Equipo", "desc", listOf("u1", "u2"))
        assertEquals("Equipo", local.getRoom(created.id)?.name)
        assertEquals("Ventas", local.updateRoom(created.id, "Ventas", null).name)
        assertEquals(listOf("u3"), local.addMembers(created.id, listOf("u3")).addedUserIds)
        val settings = local.updateGroupSettings(created.id, joinApprovalRequired = true, maxMembers = 50)
        assertEquals(true, settings.settings.joinApprovalRequired)
        assertEquals(50, settings.settings.maxMembers)
        local.removeMember(created.id, "u3")
        local.leaveRoom(created.id)
        local.dissolveRoom(created.id)
    }

    private class EmptyRoomDao : RoomDao {
        private val rooms = mutableMapOf<String, RoomInfoEntity>()

        override suspend fun findAllRooms() = rooms.values.toList()

        override suspend fun findMembers(roomId: String) = emptyList<RoomMemberEntity>()

        override fun observeRooms() = MutableStateFlow(rooms.values.toList())

        override fun observeMembers(roomId: String) = emptyFlow<List<RoomMemberEntity>>()

        override fun observeSettings(roomId: String) = MutableStateFlow<GroupSettingsEntity?>(null)

        override suspend fun findRoom(roomId: String) = rooms[roomId]

        override suspend fun upsertRoom(room: RoomInfoEntity) {
            rooms[room.id] = room
        }

        override suspend fun upsertRooms(rooms: List<RoomInfoEntity>) {
            rooms.forEach { this.rooms[it.id] = it }
        }

        override suspend fun upsertMembers(members: List<RoomMemberEntity>) = Unit

        override suspend fun upsertSettings(settings: GroupSettingsEntity) = Unit

        override suspend fun clearRooms() = rooms.clear()

        override suspend fun clearMembers(roomId: String) = Unit

        override suspend fun removeMember(roomId: String, userId: String) = Unit

        override suspend fun deleteRoomInfo(roomId: String) {
            rooms.remove(roomId)
        }

        override suspend fun deleteRooms(roomIds: List<String>) {
            roomIds.forEach(rooms::remove)
        }

        override suspend fun deleteSettings(roomId: String) = Unit

        override suspend fun clearAllMembers() = Unit

        override suspend fun clearAllSettings() = Unit
    }
}
