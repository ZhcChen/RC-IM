package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.core.config.RedCodeEnvironment
import com.redcode.im.androidapp.core.model.JoinRequestStatus
import com.redcode.im.androidapp.data.rooms.HttpRoomRemoteDataSource
import com.redcode.im.androidapp.network.APIClient
import com.redcode.im.androidapp.network.HTTPMethod
import com.redcode.im.androidapp.network.HttpResponse
import com.redcode.im.androidapp.network.RecordingTransport
import kotlinx.coroutines.test.runTest
import org.junit.Assert.*
import org.junit.Test

class HttpGroupJoinRemoteDataSourceTest {
    @Test fun readOnlyStatusDecodesApprovedWithoutInferringMembership() = runTest {
        val transport = RecordingTransport(HttpResponse(200, """{
            "room":{"id":"room-id","name":"Group","room_type":"group","description":null},
            "is_member":false,"join_approval_required":true,
            "request":{"id":"request-id","room_id":"room-id","applicant_id":"user-id","status":1}
        }"""))
        val remote = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        val status = remote.fetchJoinStatus("room-id", "test-token").toDomain()
        assertFalse(status.isMember)
        assertTrue(status.joinApprovalRequired)
        assertEquals(JoinRequestStatus.Approved, status.request?.status)
        assertEquals(HTTPMethod.GET, transport.lastRequest.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-id/join-status", transport.lastRequest.url)
        assertEquals("Bearer test-token", transport.lastRequest.headers["Authorization"])
        assertNull(transport.lastRequest.body)
    }

    @Test fun joiningUsesSeparateAuthenticatedPostAndAcceptsEmptySuccess() = runTest {
        val transport = RecordingTransport(HttpResponse(204, ""))
        val remote = HttpRoomRemoteDataSource(APIClient(RedCodeEnvironment.localEmulator(), transport))
        remote.joinGroup("room-id", "test-token")
        assertEquals(HTTPMethod.POST, transport.lastRequest.method)
        assertEquals("http://10.0.2.2:8010/rooms/room-id/join", transport.lastRequest.url)
        assertEquals("Bearer test-token", transport.lastRequest.headers["Authorization"])
    }
}
