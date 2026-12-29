package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessageDeletedReason
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RetainedNotice
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.acceptsReactions
import com.redcode.im.androidapp.core.model.hasUnentitledRetainedContent
import com.redcode.im.androidapp.core.model.presentRetained
import com.redcode.im.androidapp.core.model.retainedNoticeFor
import com.redcode.im.androidapp.core.model.withoutUnentitledRetained
import com.redcode.im.androidapp.data.chat.isPeerAccountDeletedInChain
import com.redcode.im.androidapp.data.chat.BackendChatMessage
import com.redcode.im.androidapp.data.chat.BackendChatSummary
import com.redcode.im.androidapp.data.chat.PeerEvent
import com.redcode.im.androidapp.data.chat.PeerEventKind
import com.redcode.im.androidapp.data.chat.PeerEventsResponse
import com.redcode.im.androidapp.data.chat.isEndpointMissing
import com.redcode.im.androidapp.data.chat.isMessageRuntimeConflict
import com.redcode.im.androidapp.data.chat.isPeerAccountDeleted
import com.redcode.im.androidapp.data.chat.toDomain
import com.redcode.im.androidapp.data.contacts.BackendUser
import com.redcode.im.androidapp.data.contacts.InMemoryContactsRepository
import com.redcode.im.androidapp.feature.contacts.v4.v4MainName
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.EntitlementsJson
import com.redcode.im.androidapp.data.entitlements.EntitlementsRemote
import com.redcode.im.androidapp.data.entitlements.EntitlementsRepository
import com.redcode.im.androidapp.data.entitlements.InMemoryEntitlementsCacheStore
import com.redcode.im.androidapp.data.entitlements.SendTranslationTier
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.realtime.RealtimeChatCache
import com.redcode.im.androidapp.realtime.RealtimeEventProcessor
import com.redcode.im.androidapp.realtime.WebSocketServerEvent
import java.time.Instant
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.jsonPrimitive
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 Android（T012 / 014 T026）：保留原文可见性、删除原因映射、实时事件、权益仓库、对方操作提示。 */
class Messaging019Test {
    private val json = Json { ignoreUnknownKeys = true }
    private val full = Entitlements(viewRecalled = true, peerHistoryView = true)
    private val recallOnly = Entitlements(viewRecalled = true)
    private val peerOnly = Entitlements(peerHistoryView = true)

    private fun deleted(reason: Int?, retained: String? = "hola", admin: Boolean = false, parts: List<MessagePart> = emptyList()) =
        ChatMessage(
            id = "m1",
            roomId = "r",
            senderId = "u-ana",
            senderName = "Ana",
            text = "消息已删除",
            status = MessageStatus.Sent,
            createdAt = Instant.parse("2026-11-26T08:00:00Z"),
            isDeleted = true,
            recalledByAdmin = admin,
            deletedReason = reason,
            retainedText = retained,
            parts = parts,
        )

    // region 保留原文可见性（FR-010～012）

    @Test
    fun retainedNotice_followsEntitlementMatrix() {
        // 撤回（1 / 旧数据无原因）：只认 msg.view_recalled。
        assertEquals(RetainedNotice.Recalled, deleted(MessageDeletedReason.RECALL).retainedNoticeFor(recallOnly))
        assertEquals(RetainedNotice.Recalled, deleted(null).retainedNoticeFor(recallOnly))
        assertNull(deleted(MessageDeletedReason.RECALL).retainedNoticeFor(peerOnly))
        // 对方清空（3）：只认 chat.peer_history_view。
        assertEquals(RetainedNotice.PeerClearedChat, deleted(MessageDeletedReason.CLEARED).retainedNoticeFor(peerOnly))
        assertNull(deleted(MessageDeletedReason.CLEARED).retainedNoticeFor(recallOnly))
        // 为对方删除（4）：两项任一。
        assertEquals(RetainedNotice.PeerDeletedChat, deleted(MessageDeletedReason.DELETED_FOR_BOTH).retainedNoticeFor(recallOnly))
        assertEquals(RetainedNotice.PeerDeletedChat, deleted(MessageDeletedReason.DELETED_FOR_BOTH).retainedNoticeFor(peerOnly))
        // 管理员撤回、删号清除、未开通：一律不显示。
        assertNull(deleted(MessageDeletedReason.ADMIN_RECALL).retainedNoticeFor(full))
        assertNull(deleted(MessageDeletedReason.RECALL, admin = true).retainedNoticeFor(full))
        assertNull(deleted(MessageDeletedReason.ACCOUNT_PURGED).retainedNoticeFor(full))
        assertNull(deleted(MessageDeletedReason.RECALL).retainedNoticeFor(Entitlements.None))
        // 没有原文可显示。
        assertNull(deleted(MessageDeletedReason.RECALL, retained = null).retainedNoticeFor(full))
    }

    @Test
    fun presentRetained_showsOriginalOnlyWhenEntitled_andIgnoresLocalCacheOtherwise() {
        val attachment = MessagePart(position = 0, type = MessagePartType.Image, attachment = MessageAttachment(key = "k"))
        val message = deleted(MessageDeletedReason.RECALL, retained = "hola", parts = listOf(attachment))
        val shown = message.presentRetained(recallOnly)
        assertTrue(shown.isDeleted)
        assertEquals("hola", shown.text)
        assertEquals(RetainedNotice.Recalled, shown.retainedNotice)
        assertEquals(1, shown.parts.size)
        // 未开通：本地缓存里的原文与附件都不显示。
        val hidden = message.presentRetained(Entitlements.None)
        assertEquals("消息已删除", hidden.text)
        assertNull(hidden.retainedNotice)
        assertTrue(hidden.parts.isEmpty())
        // 未删除消息原样返回。
        val normal = message.copy(isDeleted = false)
        assertEquals(normal, normal.presentRetained(Entitlements.None))
        // 列表形式。
        assertEquals(listOf(RetainedNotice.Recalled), listOf(message).presentRetained(full).map { it.retainedNotice })
    }

    @Test
    fun backendMessage_mapsDeletedReasonRetainedTextAndAccountDeleted() {
        val retained =
            json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"u","sender_nickname":"Ana","content":"原文","is_deleted":true,"deleted_reason":4,""" +
                    """"sender_account_deleted":true,"parts":[{"position":0,"part_type":"text","text":"原文"}]}""",
            ).toDomain()
        assertTrue(retained.isDeleted)
        assertEquals(MessageDeletedReason.DELETED_FOR_BOTH, retained.deletedReason)
        assertEquals("原文", retained.retainedText)
        assertTrue(retained.senderAccountDeleted)
        assertNull("已删除消息不保存原始 JSON（原文不留在本地）", retained.rawJson)
        assertEquals(RetainedNotice.PeerDeletedChat, retained.presentRetained(peerOnly).retainedNotice)

        // 管理员撤回：即使服务端带了内容也不保留。
        val admin =
            json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"u","content":"x","is_deleted":true,"deleted_reason":2,"parts":[{"position":0,"part_type":"text","text":"x"}]}""",
            ).toDomain()
        assertTrue(admin.recalledByAdmin)
        assertNull(admin.retainedText)
        assertTrue(admin.parts.isEmpty())

        // 未开通权益：服务端不带原文。
        val plain = json.decodeFromString<BackendChatMessage>("""{"id":"m","room_id":"r","sender_id":"u","content":"","is_deleted":true,"deleted_reason":1}""").toDomain()
        assertNull(plain.retainedText)
        assertNull(plain.presentRetained(full).retainedNotice)
    }

    @Test
    fun chatSummary_mapsPeerDeletedMuteUntilAndTranslatePreference() {
        val summary =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"direct","friend_nickname":"Ana","friend_remark":"Ana 客户","peer_deleted":true,""" +
                    """"muted_until":"2026-11-27T08:00:00+00:00","translate_mode":1,"translate_peer_lang":"es"}""",
            ).toDomain()
        assertTrue(summary.peerDeleted)
        assertEquals("Ana 客户（已注销）", summary.title)
        assertEquals(Instant.parse("2026-11-27T08:00:00Z"), summary.mutedUntil)
        assertEquals(1, summary.translateMode)
        assertEquals("es", summary.translatePeerLang)
        // 群聊不标注；越界的 translate_mode 回落 0。
        val group = json.decodeFromString<BackendChatSummary>("""{"room_id":"g","room_type":"group","name":"G","peer_deleted":true,"translate_mode":7}""").toDomain()
        assertFalse(group.peerDeleted)
        assertEquals("G", group.title)
        assertEquals(0, group.translateMode)
    }

    @Test
    fun friendUser_accountDeletedKeepsRemarkFirstAndTags() {
        val contact = BackendUser(id = "u", username = "deleted_u", nickname = "Ana", accountDeleted = true).toContact(remark = "Ana 客户")
        assertTrue(contact.accountDeleted)
        assertEquals("Ana 客户（已注销）", contact.displayName)
        val alive = BackendUser(id = "u", username = "ana", nickname = "Ana").toContact()
        assertEquals("Ana", alive.displayName)
        assertFalse(alive.accountDeleted)
        assertEquals("Ana 客户（已注销）", contact.v4MainName)
        // 头像首字母不取“（已注销）”括注。
        assertEquals("A", com.redcode.im.androidapp.ui.v4.v4AvatarInitials("AND019C (cuenta eliminada)"))
        assertEquals("AC", com.redcode.im.androidapp.ui.v4.v4AvatarInitials("Ana Cruz（已注销）"))
        assertEquals("(", com.redcode.im.androidapp.ui.v4.v4AvatarInitials("(x)"))
    }

    // endregion

    // region 对方操作提示与错误码

    @Test
    fun peerEventNotices_insertedByTimeAndOnlyWithinLoadedRange() {
        val m1 = deleted(null).copy(id = "a", isDeleted = false, createdAt = Instant.parse("2026-11-26T08:00:00Z"))
        val m2 = m1.copy(id = "b", createdAt = Instant.parse("2026-11-26T10:00:00Z"))
        val events =
            PeerEventsResponse(
                roomId = "r",
                events =
                    listOf(
                        com.redcode.im.androidapp.data.chat.PeerEventItem("friend_removed", "2026-11-26T09:00:00+00:00"),
                        com.redcode.im.androidapp.data.chat.PeerEventItem("history_cleared", "2026-11-25T09:00:00+00:00"),
                        com.redcode.im.androidapp.data.chat.PeerEventItem("unknown_kind", "2026-11-26T09:30:00+00:00"),
                    ),
            ).toDomain()
        assertEquals(listOf(PeerEventKind.HistoryCleared, PeerEventKind.FriendRemoved), events.map { it.kind })
        val timeline = withPeerEventNotices(listOf(m1, m2), events, "r")
        assertEquals(listOf("a", "${PEER_EVENT_NOTICE_PREFIX}friend_removed-${Instant.parse("2026-11-26T09:00:00Z").toEpochMilli()}", "b"), timeline.map { it.id })
        val notice = timeline[1]
        assertTrue(notice.isSystemNotice)
        assertEquals("对方已删除你", notice.text)
        assertEquals(listOf(m1, m2), withPeerEventNotices(listOf(m1, m2), emptyList(), "r"))
        assertEquals(listOf(PeerEvent(PeerEventKind.ChatDeleted, Instant.EPOCH)).size, 1)
    }

    @Test
    fun errorClassification() {
        assertTrue(NetworkFailure(statusCode = 409, message = "x", code = 40902).isMessageRuntimeConflict())
        assertFalse(NetworkFailure(statusCode = 409, message = "x", code = 40999).isMessageRuntimeConflict())
        assertTrue(NetworkFailure(statusCode = 404, message = "HTTP 404").isEndpointMissing())
        assertFalse(NetworkFailure(statusCode = 404, message = "x", code = 40401).isEndpointMissing())
        assertTrue(NetworkFailure(statusCode = 403, message = "x", code = 40306).isPeerAccountDeleted())
        assertEquals("对方已注销账号，无法发送消息", com.redcode.im.androidapp.ui.i18n.localizeServerMessage("Esta cuenta fue eliminada, no puedes enviarle mensajes"))
    }

    // endregion

    // region 实时事件

    private class Cache : RealtimeChatCache {
        val calls = mutableListOf<String>()

        override suspend fun applyIncomingMessage(message: ChatMessage, currentUserId: String?) {
            calls += "message:${message.id}:${message.senderAccountDeleted}"
        }

        override suspend fun markRead(roomId: String) = Unit

        override suspend fun markMessageDeleted(roomId: String, messageId: String) {
            calls += "deleted:$messageId"
        }

        override suspend fun markMessageRecalledByAdmin(roomId: String, messageId: String) {
            calls += "admin:$messageId"
        }

        override suspend fun markMessageRecalled(roomId: String, messageId: String, reason: Int, retain: Boolean) {
            calls += "recalled:$messageId:$reason:$retain"
        }

        override suspend fun removeMessages(roomId: String, messageIds: List<String>) {
            calls += "hidden:$roomId:${messageIds.joinToString(",")}"
        }

        override suspend fun applyChatDeleted(roomId: String, deletedAt: Instant) {
            calls += "chatDeleted:$roomId:$deletedAt"
        }

        override suspend fun markHistoryRetained(roomId: String, until: Instant, reason: Int) {
            calls += "retained:$roomId:$until:$reason"
        }

        override suspend fun updateMessageEdit(roomId: String, messageId: String, text: String, editedAt: Instant?) = Unit

        override suspend fun updateMessagePin(roomId: String, messageId: String, pinned: Boolean, pinnedAt: Instant?, pinnedBy: String?) = Unit

        override suspend fun applyReactionUpdate(roomId: String, messageId: String, reactionKey: String, userId: String, added: Boolean, currentUserId: String?) = Unit

        override suspend fun removeRoom(roomId: String) {
            calls += "removeRoom:$roomId"
        }

        override suspend fun refreshChats() {
            calls += "refreshChats"
        }
    }

    private fun event(raw: String): WebSocketServerEvent {
        val payload = json.parseToJsonElement(raw) as JsonObject
        return WebSocketServerEvent(payload["type"]!!.jsonPrimitive.content, payload)
    }

    @Test
    fun realtime_recallRetainsOnlyWhenEntitled_adminNever() = runTest {
        val cache = Cache()
        var entitlements = Entitlements.None
        val processor = RealtimeEventProcessor(cache, InMemoryContactsRepository(), { "me" }, entitlements = { entitlements })
        processor.handle(event("""{"type":"message_update","room_id":"r","message_id":"m1","is_deleted":true,"update_type":"deleted","deleted_reason":1}"""))
        entitlements = recallOnly
        processor.handle(event("""{"type":"message_update","room_id":"r","message_id":"m2","is_deleted":true,"update_type":"deleted"}"""))
        processor.handle(event("""{"type":"message_update","room_id":"r","message_id":"m3","is_deleted":true,"update_type":"deleted","deleted_reason":2}"""))
        // 旧服务端：只有 recalled_by_admin。
        processor.handle(event("""{"type":"message_update","room_id":"r","message_id":"m4","is_deleted":true,"update_type":"deleted","recalled_by_admin":true}"""))
        assertEquals(listOf("recalled:m1:1:false", "recalled:m2:1:true", "admin:m3", "admin:m4"), cache.calls)
    }

    @Test
    fun realtime_historyClearedRetainedKeepsHistory_otherwiseRemovesRoom() = runTest {
        val cache = Cache()
        val processor = RealtimeEventProcessor(cache, InMemoryContactsRepository(), { "me" })
        processor.handle(
            event("""{"type":"room_history_cleared","room_id":"r","cleared_by":"u","cleared_at":"2026-11-26T12:00:00+00:00","deleted_reason":4,"for_both":true,"retained":true}"""),
        )
        processor.handle(event("""{"type":"room_history_cleared","room_id":"r2","cleared_by":"u","cleared_at":"2026-11-26T12:00:00+00:00","retained":true}"""))
        processor.handle(event("""{"type":"room_history_cleared","room_id":"r3","cleared_by":"u","cleared_at":"2026-11-26T12:00:00+00:00","deleted_reason":4,"for_both":true}"""))
        assertEquals(
            listOf("retained:r:2026-11-26T12:00:00Z:4", "retained:r2:2026-11-26T12:00:00Z:3", "removeRoom:r3"),
            cache.calls,
        )
    }

    @Test
    fun realtime_hiddenChatDeletedEntitlementsAndQrToken() = runTest {
        val cache = Cache()
        val entitlementEvents = mutableListOf<JsonObject>()
        val qrEvents = mutableListOf<JsonObject>()
        val processor =
            RealtimeEventProcessor(
                cache,
                InMemoryContactsRepository(),
                { "me" },
                applyEntitlements = { entitlementEvents += it },
                applyQrTokenUpdate = { qrEvents += it },
            )
        processor.handle(event("""{"type":"messages_hidden","room_id":"r","message_ids":["a","b"]}"""))
        processor.handle(event("""{"type":"messages_hidden","room_id":"r","message_ids":[]}"""))
        processor.handle(event("""{"type":"chat_deleted","room_id":"r","deleted_at":"2026-11-26T12:00:00+00:00","for_both":false,"left_group":false}"""))
        processor.handle(event("""{"type":"chat_deleted","room_id":"g","deleted_at":"2026-11-26T12:00:00+00:00","for_both":false,"left_group":true}"""))
        processor.handle(event("""{"type":"entitlements_update","reason":"granted","plan_code":"zh_customer","data":{"entitlements":{"msg.view_recalled":true}}}"""))
        processor.handle(event("""{"type":"user_qr_token_update","token":"t","created_at":"2026-11-26T12:00:00+00:00","url":"u","qr_content":"redcode-im://u/t"}"""))
        processor.handle(event("""{"type":"message","message_id":"x","room_id":"g","sender_id":"u","content":"hola","sender_account_deleted":true}"""))
        assertEquals(
            listOf("hidden:r:a,b", "chatDeleted:r:2026-11-26T12:00:00Z", "removeRoom:g", "message:x:true"),
            cache.calls,
        )
        assertEquals(1, entitlementEvents.size)
        assertEquals("redcode-im://u/t", qrEvents.single()["qr_content"]!!.jsonPrimitive.content)
    }

    // endregion

    // region 权益仓库（014 T026）

    private class Remote(var response: String? = null, var failure: Throwable? = null) : EntitlementsRemote {
        var fetches = 0

        override suspend fun fetch(): JsonElement {
            fetches++
            failure?.let { throw it }
            return Json.parseToJsonElement(response!!)
        }
    }

    private val zhResponse =
        """{"version":"v1","entitlements":{"msg.send_translation":"forced","msg.send_translation.default_pair":{"source":"zh","target":"es"},""" +
            """"msg.receive_auto_translate_default":true,"i18n.translation_zh":true,"msg.view_recalled":true,"chat.peer_history_view":true,""" +
            """"contacts.request_conversion_stats":true},"plans":[{"code":"zh_customer"}],"next_change_at":null}"""

    @Test
    fun entitlementsJson_parsesAllKeysAndDefaults() {
        val parsed = EntitlementsJson.parse(zhResponse)
        assertTrue(parsed.viewRecalled && parsed.peerHistoryView && parsed.translationZh && parsed.receiveAutoTranslateDefault && parsed.requestConversionStats)
        assertEquals(SendTranslationTier.Forced, parsed.sendTranslation)
        assertEquals("zh" to "es", parsed.sendTranslationDefaultPair)
        assertEquals(listOf("zh_customer"), parsed.planCodes)
        assertTrue(parsed.showsAutoTranslateSettings)
        // 非法 / 缺失值按未开通。
        assertEquals(Entitlements.None, EntitlementsJson.parse("""{"entitlements":{"msg.view_recalled":"yes","msg.send_translation":"max"}}""").copy(version = null))
        assertEquals(Entitlements.None, EntitlementsJson.parse("not json"))
        assertFalse(Entitlements.None.showsAutoTranslateSettings)
    }

    @Test
    fun entitlementsRepository_cachesPerAccount_wipesOnRevoke_failsClosedOn401() = runTest {
        val cache = InMemoryEntitlementsCacheStore()
        val remote = Remote(response = zhResponse)
        var wipes = 0
        var user: String? = "u1"
        val repository = EntitlementsRepository(remote, cache, { user }, TestScope(testScheduler), enforceRetention = { _, _ -> wipes++ })
        // 无缓存 → 未开通；T045：冷启动即幂等擦除一次。
        repository.restoreCached()
        assertEquals(Entitlements.None, repository.state.value)
        assertEquals(1, wipes)
        wipes = 0
        repository.refresh()
        // 全部开通：不擦除。
        assertEquals(0, wipes)
        assertTrue(repository.state.value.viewRecalled)
        assertTrue(com.redcode.im.androidapp.data.entitlements.AccountEntitlements.current.viewRecalled)
        assertTrue(cache.load("u1")!!.contains("zh_customer"))

        // WS 取消：立即隐藏并擦除本地保留原文。
        repository.applyEvent(
            Json.parseToJsonElement("""{"type":"entitlements_update","reason":"revoked","plan_code":"zh_customer","data":{"entitlements":{}}}""") as JsonObject,
        )
        assertFalse(repository.state.value.viewRecalled)
        assertEquals(1, wipes)

        // 断网保留当前值；401 按未开通处理。
        repository.applyEvent(Json.parseToJsonElement("""{"type":"entitlements_update","data":$zhResponse}""") as JsonObject)
        remote.failure = java.io.IOException("offline")
        repository.refresh()
        assertTrue(repository.state.value.peerHistoryView)
        remote.failure = NetworkFailure(statusCode = 401, message = "HTTP 401")
        repository.refresh()
        assertEquals(Entitlements.None, repository.state.value)
        assertEquals(2, wipes)

        // 另一账号：不复用上一账号缓存。
        user = "u2"
        repository.restoreCached()
        assertEquals(Entitlements.None, repository.state.value)
        repository.clear()
        assertNull(cache.load("u2"))
        com.redcode.im.androidapp.data.entitlements.AccountEntitlements.update(Entitlements.None)
    }

    // endregion

    // region 019 T045：T040 复核修复（Android）

    private fun responseWith(nextChangeAt: String?, peer: Boolean = true) =
        """{"version":"v2","entitlements":{"msg.view_recalled":true,"chat.peer_history_view":$peer},"next_change_at":${nextChangeAt?.let { "\"$it\"" } ?: "null"}}"""

    @Test
    fun entitlementsRepository_enforcesWheneverNotFullyEntitled_includingPartialRevokeOfPeerHistory() = runTest {
        val cache = InMemoryEntitlementsCacheStore()
        val seen = mutableListOf<Entitlements>()
        val narrowedFlags = mutableListOf<Boolean>()
        val remote = Remote(response = responseWith(null, peer = true))
        val repository =
            EntitlementsRepository(remote, cache, { "u1" }, TestScope(testScheduler), enforceRetention = { value, narrowed -> seen += value; narrowedFlags += narrowed })
        // 全部开通：不擦除。
        repository.refresh()
        assertTrue(seen.isEmpty())
        // 收窄为只开通撤回：擦除并标记“收窄”（调用方据此重拉 /chats 刷新末条预览）。
        remote.response = responseWith(null, peer = false)
        repository.refresh()
        assertEquals(listOf(true), narrowedFlags)
        // 只开通撤回：对方清空（3）的保留原文必须擦（复核 S1 客户端部分）。
        assertEquals(listOf(Entitlements(viewRecalled = true, version = "v2")), seen.map { it.copy(planCodes = emptyList()) })
        // 每次采用都再擦一次（幂等），不只在“开通 → 未开通”那一刻。
        repository.refresh()
        assertEquals(2, seen.size)
        assertEquals(listOf(true, false), narrowedFlags)
        com.redcode.im.androidapp.data.entitlements.AccountEntitlements.update(Entitlements.None)
    }

    @Test
    fun entitlementsRepository_wipeFailureIsLoggedAndRetried() = runTest {
        var attempts = 0
        val logged = mutableListOf<String>()
        val repository =
            EntitlementsRepository(
                remote = null,
                cache = InMemoryEntitlementsCacheStore(),
                currentUserId = { "u1" },
                scope = this,
                enforceRetention = { _, _ ->
                    attempts++
                    if (attempts < 3) error("db busy")
                },
                logFailure = { message, _ -> logged += message },
                retryDelaysMillis = listOf(1_000L, 1_000L, 1_000L),
            )
        repository.restoreCached()
        assertEquals(1, attempts)
        assertEquals(1, logged.size)
        testScheduler.advanceTimeBy(1_001)
        assertEquals(2, attempts)
        testScheduler.advanceTimeBy(1_001)
        assertEquals(3, attempts)
        testScheduler.advanceUntilIdle()
        assertEquals("成功后不再重试", 3, attempts)
        assertEquals(listOf("retention wipe failed attempt=1", "retention wipe failed attempt=2"), logged)
        repository.clear()
    }

    @Test
    fun entitlementsRepository_offlinePastNextChangeAt_failsClosed() = runTest {
        var now = Instant.parse("2026-11-27T10:00:00Z")
        val cache = InMemoryEntitlementsCacheStore()
        val remote = Remote(response = responseWith("2026-11-27T11:00:00Z"))
        val repository = EntitlementsRepository(remote, cache, { "u1" }, TestScope(testScheduler), now = { now })
        repository.refresh()
        assertTrue(repository.state.value.peerHistoryView)
        // 离线跨过到期时间：刷新失败也不再沿用原权益。
        now = Instant.parse("2026-11-27T11:00:01Z")
        remote.failure = java.io.IOException("offline")
        repository.refresh()
        assertEquals(Entitlements.None, repository.state.value)

        // 冷启动：缓存已过期 → 不采用。
        val cold = EntitlementsRepository(remote, cache, { "u1" }, TestScope(testScheduler), now = { now })
        cold.restoreCached()
        assertEquals(Entitlements.None, cold.state.value)
        // 未过期的缓存照常采用。
        now = Instant.parse("2026-11-27T10:30:00Z")
        val warm = EntitlementsRepository(remote, cache, { "u1" }, TestScope(testScheduler), now = { now })
        warm.restoreCached()
        assertTrue(warm.state.value.viewRecalled)
        com.redcode.im.androidapp.data.entitlements.AccountEntitlements.update(Entitlements.None)
    }

    @Test
    fun entitlementsRepository_expiryTimerWithoutNetwork_appliesNone() = runTest {
        var now = Instant.parse("2026-11-27T10:00:00Z")
        val remote = Remote(response = responseWith("2026-11-27T10:00:10Z"))
        val repository = EntitlementsRepository(remote, InMemoryEntitlementsCacheStore(), { "u1" }, this, now = { now })
        repository.refresh()
        assertTrue(repository.state.value.viewRecalled)
        remote.failure = java.io.IOException("offline")
        now = Instant.parse("2026-11-27T10:00:12Z")
        testScheduler.advanceTimeBy(11_001)
        testScheduler.runCurrent()
        assertEquals(Entitlements.None, repository.state.value)
        repository.clear()
    }

    @Test
    fun unentitledRetainedContent_matrix() {
        val withParts = listOf(MessagePart(position = 0, type = MessagePartType.Image, attachment = MessageAttachment(key = "k")))
        val cleared = deleted(MessageDeletedReason.CLEARED, parts = withParts)
        assertFalse(cleared.hasUnentitledRetainedContent(peerOnly))
        assertTrue(cleared.hasUnentitledRetainedContent(recallOnly))
        val stripped = cleared.withoutUnentitledRetained(recallOnly)
        assertNull(stripped.retainedText)
        assertTrue(stripped.parts.isEmpty())
        // 管理员撤回 / 删号清除即使全部开通也不留。
        assertTrue(deleted(MessageDeletedReason.ADMIN_RECALL).hasUnentitledRetainedContent(full))
        assertTrue(deleted(MessageDeletedReason.ACCOUNT_PURGED).hasUnentitledRetainedContent(full))
        // 已经没有内容 / 未删除：无需擦除。
        assertFalse(deleted(MessageDeletedReason.RECALL, retained = null).hasUnentitledRetainedContent(Entitlements.None))
        assertFalse(deleted(MessageDeletedReason.RECALL).copy(isDeleted = false).hasUnentitledRetainedContent(Entitlements.None))
        // 为对方删除：任一项即可保留。
        assertFalse(deleted(MessageDeletedReason.DELETED_FOR_BOTH).hasUnentitledRetainedContent(peerOnly))
        assertTrue(deleted(MessageDeletedReason.DELETED_FOR_BOTH).hasUnentitledRetainedContent(Entitlements.None))
    }

    @Test
    fun backendMessage_peerClearedRetained_mapsToPeerClearedLabel() {
        // T043 约定：私聊对方清空对权益者返回 is_deleted=true, deleted_reason=3 并带原文。
        val message =
            json.decodeFromString<BackendChatMessage>(
                """{"id":"m","room_id":"r","sender_id":"u","content":"原文","is_deleted":true,"deleted_reason":3,"parts":[{"position":0,"part_type":"text","text":"原文"}]}""",
            ).toDomain()
        assertEquals("原文", message.retainedText)
        assertEquals(RetainedNotice.PeerClearedChat, message.presentRetained(peerOnly).retainedNotice)
        assertEquals("原文", message.presentRetained(peerOnly).text)
        assertNull(message.presentRetained(recallOnly).retainedNotice)
    }

    @Test
    fun retainedMessages_cannotReact_orExportMedia() {
        val retained = deleted(MessageDeletedReason.RECALL).presentRetained(recallOnly)
        assertFalse(retained.acceptsReactions)
        assertFalse(mediaPreviewAllowsExport(retained))
        val normal = retained.copy(isDeleted = false, retainedNotice = null)
        assertTrue(normal.acceptsReactions)
        assertTrue(mediaPreviewAllowsExport(normal))
        assertTrue("找不到所在消息时不额外限制", mediaPreviewAllowsExport(null))
    }

    @Test
    fun forwardTargets_excludePeerDeletedDirectChats() {
        val chats =
            listOf(
                com.redcode.im.androidapp.core.model.ChatSummary(roomId = "src", title = "源", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct, lastMessagePreview = "", updatedAt = Instant.EPOCH),
                com.redcode.im.androidapp.core.model.ChatSummary(roomId = "gone", title = "Ana", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct, lastMessagePreview = "", updatedAt = Instant.EPOCH, peerDeleted = true),
                com.redcode.im.androidapp.core.model.ChatSummary(roomId = "ok", title = "Luis", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct, lastMessagePreview = "", updatedAt = Instant.EPOCH),
            )
        assertEquals(listOf("ok"), MessageForwardUiState(sourceRoomId = "src", chats = chats).filteredChats.map { it.roomId })
    }

    @Test
    fun peerAccountDeleted_isDetectedThroughSendFailureWrapper() {
        val wrapped = com.redcode.im.androidapp.data.chat.MessageSendFailure("local-1", NetworkFailure(statusCode = 403, message = "x", code = 40306))
        assertTrue(wrapped.isPeerAccountDeletedInChain())
        assertFalse(com.redcode.im.androidapp.data.chat.MessageSendFailure("local-1", NetworkFailure(statusCode = 403, message = "x", code = 40301)).isPeerAccountDeletedInChain())
    }

    @Test
    fun chatSummaryCutoff_isLaterOfHistoryClearedAndChatDeleted() {
        val summary =
            json.decodeFromString<BackendChatSummary>(
                """{"room_id":"r","room_type":"direct","history_cleared_at":"2026-11-27T08:00:00+00:00","chat_deleted_at":"2026-11-27T09:00:00.5+00:00"}""",
            )
        assertEquals(Instant.parse("2026-11-27T09:00:00.5Z"), summary.localHistoryCutoff)
        assertNull(json.decodeFromString<BackendChatSummary>("""{"room_id":"r"}""").localHistoryCutoff)
    }

    // endregion
}
