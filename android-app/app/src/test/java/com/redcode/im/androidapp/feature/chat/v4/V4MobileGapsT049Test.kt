package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.chat.PeerEventItem
import com.redcode.im.androidapp.data.chat.PeerEventsResponse
import com.redcode.im.androidapp.feature.chat.ChatDetailViewModel
import com.redcode.im.androidapp.feature.chat.GroupMemberRole
import com.redcode.im.androidapp.feature.discover.QrCardExport
import com.redcode.im.androidapp.feature.rooms.v4.V4GroupPermissions
import java.time.LocalDateTime
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** 011 T049：对方删除你锁定、群聊清空权限、二维码导出规则与文案。 */
@OptIn(ExperimentalCoroutinesApi::class)
class V4MobileGapsT049Test {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @Test
    fun peerRemovedLock_onlyDirectWithEntitlementAndFlagAndNotDeletedAccount() {
        assertTrue(v4PeerRemovedYouLock(ChatRoomType.Direct, peerHistoryView = true, removedByPeer = true, peerAccountDeleted = false))
        assertFalse("未开通权益不锁定", v4PeerRemovedYouLock(ChatRoomType.Direct, peerHistoryView = false, removedByPeer = true, peerAccountDeleted = false))
        assertFalse(v4PeerRemovedYouLock(ChatRoomType.Direct, peerHistoryView = true, removedByPeer = false, peerAccountDeleted = false))
        assertFalse("群聊不适用", v4PeerRemovedYouLock(ChatRoomType.Group, peerHistoryView = true, removedByPeer = true, peerAccountDeleted = false))
        assertFalse("对方已注销的锁定优先", v4PeerRemovedYouLock(ChatRoomType.Direct, peerHistoryView = true, removedByPeer = true, peerAccountDeleted = true))
    }

    @Test
    fun viewModel_exposesRemovedByPeerAndKeepsItOnFailedRefresh() =
        runTest {
            val repository = PeerEventsRepository()
            val viewModel = ChatDetailViewModel(repository, "room", "me", "Me")
            assertFalse(viewModel.peerRemovedYou.value)
            repository.response = PeerEventsResponse(roomId = "room", events = listOf(PeerEventItem(type = "friend_removed", at = "2026-12-01T08:00:00Z")), removedByPeer = true)
            viewModel.refreshPeerEvents()
            advanceUntilIdle()
            assertTrue(viewModel.peerRemovedYou.value)
            // 一次读取失败不解除锁定。
            repository.fail = true
            viewModel.refreshPeerEvents()
            advanceUntilIdle()
            assertTrue(viewModel.peerRemovedYou.value)
            // 对方重新加回（服务端 removed_by_peer=false）后解除。
            repository.fail = false
            repository.response = PeerEventsResponse(roomId = "room", removedByPeer = false)
            viewModel.refreshPeerEvents()
            advanceUntilIdle()
            assertFalse(viewModel.peerRemovedYou.value)
        }

    @Test
    fun groupClearHistory_ownerOnlyAndServerMustStoreMessages() {
        assertTrue(V4GroupPermissions(GroupMemberRole.Owner).canClearHistory(serverStoresMessages = true))
        assertFalse(V4GroupPermissions(GroupMemberRole.Owner).canClearHistory(serverStoresMessages = false))
        assertFalse(V4GroupPermissions(GroupMemberRole.Admin).canClearHistory(serverStoresMessages = true))
        assertFalse(V4GroupPermissions(GroupMemberRole.Member).canClearHistory(serverStoresMessages = true))
    }

    @Test
    fun qrExport_storagePermissionOnlyBelowAndroid10AndPngName() {
        assertTrue(QrCardExport.needsStoragePermission(28))
        assertTrue(QrCardExport.needsStoragePermission(24))
        assertFalse(QrCardExport.needsStoragePermission(29))
        assertFalse(QrCardExport.needsStoragePermission(35))
        assertEquals("Chatly_QR_20261201_083005.png", QrCardExport.fileName(LocalDateTime.of(2026, 12, 1, 8, 30, 5)))
    }

    @Test
    fun strings_presentInNineLocales() {
        assertLocalized(
            "strings_v4_011_t049.xml",
            listOf(
                "v4_011m_peer_removed_title", "v4_011m_peer_removed_text", "v4_011m_peer_removed_delete_chat", "v4_011m_view_pinned",
                "v4_011m_no_pinned_messages", "v4_011m_qr_save", "v4_011m_qr_share", "v4_011m_qr_reset_short", "v4_011m_qr_saved",
                "v4_011m_qr_save_failed", "v4_011m_qr_storage_denied", "v4_011m_qr_share_title", "v4_011m_qr_share_failed", "v4_011m_qr_reset_foot", "v4_translate_unavailable_retry",
            ),
        )
    }

    private class PeerEventsRepository : ChatRepository by InMemoryChatRepository() {
        var response: PeerEventsResponse? = null
        var fail = false

        override suspend fun fetchPeerEvents(roomId: String): PeerEventsResponse? {
            if (fail) throw IllegalStateException("network")
            return response
        }
    }
}
