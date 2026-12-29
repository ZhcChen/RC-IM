package com.redcode.im.androidapp.data.rooms

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HttpRequest
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.HttpTransport
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 FR-034：建群 / 加成员响应里的邀请与被拒结果解析与提示。 */
class GroupAddOutcomeTest {
    private val json = Json { ignoreUnknownKeys = true }

    @Test
    fun addMembersResponse_parsesInvitedAndRejectedUnion() {
        val response =
            json.decodeFromString<AddGroupMembersResponse>(
                """{"added_user_ids":["a"],"skipped_user_ids":["s"],"invited_user_ids":["i1","i2","i1"],"rejected_user_ids":["r1"],"rejected":[{"user_id":"r1","reason":"blocked"},{"user_id":"r2","reason":"blocked"}]}""",
            )
        val result = response.toDomain()
        assertEquals(listOf("a"), result.addedUserIds)
        assertEquals(listOf("s"), result.skippedUserIds)
        assertEquals(listOf("i1", "i2"), result.invitedUserIds)
        assertEquals(listOf("r1", "r2"), result.rejectedUserIds)
        val outcome = GroupAddOutcome.from(result)
        assertTrue(outcome.needsNotice)
        assertEquals(listOf("已向 2 人发送邀请", "2 人无法添加"), outcome.noticeLines())
    }

    @Test
    fun oldServerResponse_hasNoNotice() {
        val result = json.decodeFromString<AddGroupMembersResponse>("""{"added_user_ids":["a"],"skipped_user_ids":[]}""").toDomain()
        val outcome = GroupAddOutcome.from(result)
        assertFalse(outcome.needsNotice)
        assertEquals(emptyList<String>(), outcome.noticeLines())
    }

    @Test
    fun addMembersResponse_parsesReaddedUserIds() {
        val response =
            json.decodeFromString<AddGroupMembersResponse>(
                """{"added_user_ids":["a","b"],"skipped_user_ids":[],"invited_user_ids":[],"rejected_user_ids":[],"readded_user_ids":["b","b"]}""",
            )
        val result = response.toDomain()
        assertEquals(listOf("b"), result.readdedUserIds)
        val outcome = GroupAddOutcome.from(result)
        assertTrue(outcome.needsNotice)
        assertEquals(listOf("其中 1 人曾被移出"), outcome.noticeLines())
    }

    @Test
    fun onlyInvitedOrOnlyRejected_showsOneLine() {
        assertEquals(listOf("已向 1 人发送邀请"), GroupAddOutcome.of(emptyList(), emptyList(), listOf("x"), emptyList(), emptyList()).noticeLines())
        assertEquals(listOf("3 人无法添加"), GroupAddOutcome.of(emptyList(), emptyList(), emptyList(), listOf("a", "b"), listOf(BackendRejectedMember("c", "blocked"))).noticeLines())
        // 019 T043：拒绝原因 account_unavailable（不存在 / 已注销 / 已封禁）同样计入“无法添加”。
        assertEquals(listOf("1 人无法添加"), GroupAddOutcome.of(emptyList(), emptyList(), emptyList(), emptyList(), listOf(BackendRejectedMember("d", "account_unavailable"))).noticeLines())
        // 同一人既在邀请又在被拒里时按被拒计。
        val both = GroupAddOutcome.of(emptyList(), emptyList(), listOf("x"), listOf("x"), emptyList())
        assertEquals(0, both.invitedCount)
        assertEquals(1, both.rejectedCount)
    }

    @Test
    fun createGroup_recordsOutcomeForRoomAndTakeOnce() =
        runTest {
            val body =
                """{"room":{"id":"room-1","name":"G","room_type":"group","owner_id":"me"},"added_user_ids":[],"invited_user_ids":["u2"],"rejected_user_ids":["u3"],"rejected":[{"user_id":"u3","reason":"blocked"}]}"""
            val transport =
                object : HttpTransport {
                    override suspend fun execute(request: HttpRequest): HttpResponse = HttpResponse(200, body)
                }
            val source = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment("http://127.0.0.1:8010/", "ws://127.0.0.1:8010/ws"), transport = transport))
            val room = source.createGroup("G", null, listOf("u2", "u3"), "tok")
            assertEquals("room-1", room.id)
            val outcome = GroupCreateOutcomes.take("room-1")
            assertEquals(listOf("u2"), outcome?.invitedUserIds)
            assertEquals(listOf("u3"), outcome?.rejectedUserIds)
            assertNull(GroupCreateOutcomes.take("room-1"))
        }
}
