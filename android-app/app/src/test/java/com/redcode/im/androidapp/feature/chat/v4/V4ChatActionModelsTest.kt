package com.redcode.im.androidapp.feature.chat.v4

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatRoomType
import com.redcode.im.androidapp.core.model.ChatSummary
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageReadInfo
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.RoomMember
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.feature.chat.MessageForwardViewModel
import com.redcode.im.androidapp.feature.chat.MessageTranslation
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.feature.chat.TranslationPhase
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Copy
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Delete
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Edit
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Favorite
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Forward
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.HideTranslation
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Pin
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.ReadTime
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Reads
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Recall
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Reply
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Retry
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Select
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.ShowTranslation
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Translate
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Unfavorite
import com.redcode.im.androidapp.feature.chat.v4.V4MessageMenuItem.Unpin
import java.time.Instant
import java.time.ZoneId
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

private const val NOTICE = "你与 Ana 已成为好友，开始聊天吧！"

/** v4 聊天页交互纯逻辑（011 T027 第二部分 2a）：菜单矩阵、已读堆叠与详情、多选、置顶轮换、搜索跳转与高亮、多条转发。 */
@OptIn(ExperimentalCoroutinesApi::class)
class V4ChatActionModelsTest {
    @get:Rule val mainDispatcherRule = MainDispatcherRule()

    private val me = "u-me"
    private val base = Instant.parse("2026-11-20T10:00:00Z")
    private val zone = ZoneId.of("UTC")

    private fun message(
        id: String = "m1",
        sender: String = me,
        text: String = "hola",
        status: MessageStatus = MessageStatus.Sent,
        minutes: Long = 0,
        deleted: Boolean = false,
        pinned: Boolean = false,
        parts: List<MessagePart> = emptyList(),
        messageType: String? = null,
    ) = ChatMessage(
        id = id,
        roomId = "room",
        senderId = sender,
        senderName = sender,
        text = text,
        status = status,
        createdAt = base.plusSeconds(minutes * 60),
        isDeleted = deleted,
        isPinned = pinned,
        parts = parts,
        messageType = messageType,
    )

    private fun reader(id: String, minutes: Long, nickname: String? = null, username: String = id) =
        MessageReadInfo(userId = id, username = username, nickname = nickname, readAt = base.plusSeconds(minutes * 60))

    private fun menu(
        message: ChatMessage,
        roomType: ChatRoomType = ChatRoomType.Group,
        favorited: Boolean = false,
        canTranslate: Boolean = false,
        translation: V4TranslationMenuState = V4TranslationMenuState.None,
        canPin: Boolean = true,
        canRecall: Boolean = false,
    ): List<V4MessageMenuItem> {
        val items =
            v4MessageMenuItems(
                V4MessageMenuContext(
                    message = message,
                    currentUserId = me,
                    roomType = roomType,
                    isFavorited = favorited,
                    canTranslate = canTranslate,
                    translationState = translation,
                    canPin = canPin,
                    canRecallOthers = canRecall,
                ),
            )
        // 任何组合都必须是统一顺序（枚举声明顺序）的子序列。
        assertEquals("顺序必须与 v3 统一顺序一致：$items", items.sortedBy { it.ordinal }, items)
        return items
    }

    // region 菜单

    @Test
    fun groupOwnDeliveredMessageHasReadsAndDelete() {
        assertEquals(
            listOf(Reply, Copy, Forward, Favorite, Translate, Reads, Pin, Edit, Select, Recall, Delete),
            menu(message(), canTranslate = true),
        )
    }

    @Test
    fun privateOwnMessageShowsReadTimeInsteadOfReads() {
        val items = menu(message(), roomType = ChatRoomType.Direct)
        assertTrue(ReadTime in items)
        assertFalse(Reads in items)
    }

    @Test
    fun favoriteChatHasNoReadEntry() {
        val items = menu(message(), roomType = ChatRoomType.Favorite)
        assertFalse(Reads in items || ReadTime in items)
    }

    @Test
    fun othersMessageInGroupHasRecallOnlyForManagers() {
        val other = message(sender = "u-ana")
        // 019：他人消息也可“删除（仅自己）”；撤回只给群主 / 管理员。
        assertEquals(listOf(Reply, Copy, Forward, Favorite, Pin, Select, Delete), menu(other))
        assertEquals(listOf(Reply, Copy, Forward, Favorite, Pin, Select, Recall, Delete), menu(other, canRecall = true))
        // 私聊里没有撤回他人
        assertFalse(Recall in menu(other, roomType = ChatRoomType.Direct, canRecall = true))
    }

    @Test
    fun failedLocalMessageStartsWithRetryAndHasNoServerActions() {
        val failed = message(id = "local-1", status = MessageStatus.Failed)
        // 本地失败消息不能撤回，只能本地删除。
        assertEquals(listOf(Retry, Reply, Copy, Select, Delete), menu(failed, canPin = true))
        val interrupted = message(id = "local-2", status = MessageStatus.Interrupted)
        assertEquals(Retry, menu(interrupted).first())
        val pending = message(id = "local-3", status = MessageStatus.Pending)
        assertFalse(Retry in menu(pending))
        assertFalse(Reads in menu(pending))
    }

    @Test
    fun unknownTypeHasNoCopyEditOrTranslate() {
        val unknown = message(messageType = "future_card", text = "texto de respaldo")
        val items = menu(unknown, canTranslate = true)
        assertFalse(Copy in items)
        assertFalse(Edit in items)
        assertFalse(Translate in items)
        assertTrue(Reply in items && Select in items && Delete in items)
    }

    @Test
    fun translationStatesAndToggles() {
        val other = message(sender = "u-ana")
        assertTrue(Translate in menu(other, canTranslate = true))
        assertTrue(HideTranslation in menu(other, canTranslate = true, translation = V4TranslationMenuState.Shown))
        assertTrue(ShowTranslation in menu(other, canTranslate = true, translation = V4TranslationMenuState.Hidden))
        assertFalse(Translate in menu(other, canTranslate = false))
        assertTrue(Unfavorite in menu(other, favorited = true))
        assertTrue(Unpin in menu(message(sender = "u-ana", pinned = true)))
        assertFalse(Pin in menu(other, canPin = false))
    }

    @Test
    fun translationMenuStateFollowsTranslationPhase() {
        val lang = TranslationLanguage.entries.first()
        fun tr(phase: TranslationPhase, collapsed: Boolean = false) = MessageTranslation("hola", lang, lang, phase, collapsed = collapsed)
        assertEquals(V4TranslationMenuState.None, V4TranslationMenuState.of(null))
        assertEquals(V4TranslationMenuState.None, V4TranslationMenuState.of(tr(TranslationPhase.Loading)))
        assertEquals(V4TranslationMenuState.Shown, V4TranslationMenuState.of(tr(TranslationPhase.Success)))
        assertEquals(V4TranslationMenuState.Hidden, V4TranslationMenuState.of(tr(TranslationPhase.Success, collapsed = true)))
    }

    @Test
    fun pollMessageCannotBeForwardedOrEdited() {
        val poll = message(text = "¿Cuál?", parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, pollId = "p1")))
        val items = menu(poll)
        assertFalse(Forward in items)
        assertFalse(Edit in items)
        assertFalse(Copy in items)
        assertTrue(Favorite in items)
    }

    @Test
    fun deletedMessageOnlyKeepsReply() {
        assertEquals(listOf(Reply), menu(message(deleted = true)))
    }

    @Test
    fun menuItemsDangerFlags() {
        assertTrue(Recall.danger && Delete.danger)
        assertFalse(V4MessageMenuItem.entries.filter { it != Recall && it != Delete }.any { it.danger })
    }

    // endregion

    // region 已读堆叠与详情

    @Test
    fun readStackCapsAtFiveAndSortsLatestFirst() {
        assertTrue(V4ReadStack.of(emptyList()).isEmpty)
        assertEquals(0, V4ReadStack.of(emptyList()).avatars.size)
        val one = V4ReadStack.of(listOf(reader("a", 1)))
        assertEquals(1, one.total)
        assertEquals(listOf("a"), one.avatars.map { it.userId })
        val five = V4ReadStack.of((1..5).map { reader("u$it", it.toLong()) })
        assertEquals(5, five.avatars.size)
        assertEquals("u5", five.avatars.first().userId)
        val seven = V4ReadStack.of((1..7).map { reader("u$it", it.toLong()) })
        assertEquals(7, seven.total)
        assertEquals(listOf("u7", "u6", "u5", "u4", "u3"), seven.avatars.map { it.userId })
        assertEquals(236, V4ReadStack.of((1..7).map { reader("u$it", it.toLong()) }, total = 236).total)
    }

    @Test
    fun readersExcludeSenderOwnCursor() {
        val readers = listOf(reader(me, 0), reader("a", 1), reader("b", 2))
        val others = v4ReadersExcludingSender(readers, me)
        assertEquals(listOf("a", "b"), others.map { it.userId })
        assertEquals(2, V4ReadStack.of(others).total)
    }

    @Test
    fun readRowsEarliestFirstWithRemarkAndPrivacy() {
        val readers = listOf(reader("b", 5, nickname = "Bea"), reader("a", 1, nickname = "Ana", username = "ana52"))
        val rows = v4ReadRows(readers, emptyList(), mapOf("a" to "Ana Cliente"), adminOnly = false)
        assertEquals(listOf("a", "b"), rows.map { it.userId })
        assertEquals("Ana Cliente", rows[0].name)
        assertEquals("Ana", rows[0].originalName)
        assertEquals("@ana52", rows[0].account)
        assertNull(rows[1].originalName)
        // 资料仅管理员可见：服务端把账号置空，不回落显示账号。
        val hidden = v4ReadRows(listOf(reader("c", 2, nickname = null, username = "")), emptyList(), emptyMap(), adminOnly = true)
        assertNull(hidden.single().account)
        assertFalse(hidden.single().name.startsWith("@"))
    }

    @Test
    fun unreadRowsExcludeSenderAndReaders() {
        val members = listOf(RoomMember("u-me", "me"), RoomMember("a", "ana"), RoomMember("b", "bea"), RoomMember("c", "carl"))
        val rows = v4UnreadRows(members, listOf(reader("a", 1)), senderId = "u-me", remarks = emptyMap(), adminOnly = false)
        assertEquals(listOf("b", "c"), rows.map { it.userId })
        assertTrue(rows.all { it.readAt == null })
    }

    @Test
    fun privateReadStatus() {
        val sent = message()
        assertEquals(V4PrivateReadStatus.Read(base), v4PrivateReadStatus(sent, listOf(reader("peer", 0)), "peer"))
        assertEquals(V4PrivateReadStatus.Delivered, v4PrivateReadStatus(sent, listOf(reader("other", 0)), "peer"))
        assertEquals(V4PrivateReadStatus.Sending, v4PrivateReadStatus(message(id = "local-1", status = MessageStatus.Pending), emptyList(), "peer"))
        // 名单里没有对方（超过保留期 / 旧服务端只有逐条记录），但消息已按水位线标为已读：已读、无时间。
        assertEquals(V4PrivateReadStatus.Read(null), v4PrivateReadStatus(sent.copy(readByOthers = true), emptyList(), "peer"))
        assertEquals(V4PrivateReadStatus.Read(base), v4PrivateReadStatus(sent.copy(readByOthers = true), listOf(reader("peer", 0)), "peer"))
        // 名单时间是水位近似值：已读但不显示时间；群聊行同样不带时间。
        val approx = reader("peer", 0).copy(readAtApproximate = true)
        assertEquals(V4PrivateReadStatus.Read(null), v4PrivateReadStatus(sent, listOf(approx), "peer"))
        assertNull(v4ReadRows(listOf(approx), emptyList(), emptyMap(), adminOnly = false).single().readAt)
    }

    @Test
    fun readTimeLabels() {
        val now = Instant.parse("2026-11-20T18:00:00Z")
        assertEquals("09:06", v4ReadTimeLabel(Instant.parse("2026-11-20T09:06:00Z"), now, zone, "Ayer"))
        assertEquals("Ayer 23:10", v4ReadTimeLabel(Instant.parse("2026-11-19T23:10:00Z"), now, zone, "Ayer"))
        assertEquals("11-02 08:00", v4ReadTimeLabel(Instant.parse("2026-11-02T08:00:00Z"), now, zone, "Ayer"))
    }

    // endregion

    // region 多选

    @Test
    fun selectionToggleAndUnselectable() {
        val a = message(id = "a")
        var selection = V4MessageSelection().toggle(a)
        assertEquals(1, selection.count)
        selection = selection.toggle(a)
        assertEquals(0, selection.count)
        val deleted = message(id = "d", deleted = true)
        assertEquals(0, V4MessageSelection().toggle(deleted).count)
        val notice = message(id = "n", sender = "system", text = NOTICE)
        assertFalse(V4MessageSelection.isSelectable(notice))
    }

    @Test
    fun selectionPruneAndChronologicalOrder() {
        val a = message(id = "a", minutes = 2)
        val b = message(id = "b", minutes = 1)
        val selection = V4MessageSelection(setOf("a", "b", "gone"))
        assertEquals(setOf("a", "b"), selection.prune(listOf(a, b)).ids)
        assertEquals(listOf("b", "a"), selection.selected(listOf(a, b)).map { it.id })
    }

    @Test
    fun selectionActions() {
        val mine = message(id = "a", text = "uno", minutes = 1)
        val other = message(id = "b", sender = "u-ana", text = "dos", minutes = 0)
        val poll = message(id = "p", parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, pollId = "p1")))
        assertEquals(V4MessageSelection.Actions(forward = false, copy = false, delete = false, recall = false), V4MessageSelection.actions(emptyList(), me))
        assertEquals(V4MessageSelection.Actions(forward = true, copy = true, delete = true, recall = true, favorite = true), V4MessageSelection.actions(listOf(mine), me))
        // 019：含他人消息仍可删除（仅自己）；撤回需要全部是自己的，或群主 / 管理员在群里。
        assertEquals(V4MessageSelection.Actions(forward = true, copy = true, delete = true, recall = false, favorite = true), V4MessageSelection.actions(listOf(mine, other), me))
        assertTrue(V4MessageSelection.actions(listOf(mine, other), me, ChatRoomType.Group) { true }.recall)
        assertFalse(V4MessageSelection.actions(listOf(mine, other), me, ChatRoomType.Direct) { true }.recall)
        assertFalse(V4MessageSelection.actions(listOf(mine), me, ChatRoomType.Favorite).recall)
        assertFalse(V4MessageSelection.actions(listOf(mine, poll), me).forward)
        val localFailed = V4MessageSelection.actions(listOf(message(id = "local-1", status = MessageStatus.Failed)), me)
        assertTrue(localFailed.delete)
        // 011 T052：本地未发出的消息没有服务端 id，不能收藏。
        assertFalse(localFailed.favorite)
        assertFalse(localFailed.recall)
        assertEquals("dos\n\nuno", V4MessageSelection.copyText(listOf(mine, other)))
        assertNull(V4MessageSelection.copyText(listOf(poll)))
    }

    @Test
    fun retainedMessageOnlyAllowsCopyTranslateAndDelete() {
        val retained =
            message(id = "r", sender = "u-ana", text = "原文").copy(
                isDeleted = true,
                retainedNotice = com.redcode.im.androidapp.core.model.RetainedNotice.Recalled,
            )
        assertEquals(listOf(Copy, Translate, Delete), menu(retained, canTranslate = true, canPin = true, canRecall = true))
        // 未开通权益（无标注）的已撤回占位：没有复制 / 翻译 / 撤回。
        val placeholder = retained.copy(retainedNotice = null, text = "消息已删除")
        val items = menu(placeholder, canTranslate = true, canRecall = true)
        assertFalse(Copy in items || Translate in items || Recall in items || Delete in items)
        assertFalse(V4MessageSelection.isSelectable(retained))
    }

    // endregion

    // region 置顶条

    @Test
    fun pinnedCarouselRotatesFromLatestToEarlierAndLoops() {
        val pins = listOf("p3", "p2", "p1") // 最近置顶在前
        var carousel = V4PinnedCarousel()
        assertEquals("p3", carousel.current(pins))
        assertEquals(3, carousel.ordinal(3))
        val jumped = mutableListOf<String?>()
        repeat(4) {
            val (target, next) = carousel.advance(pins)
            jumped += target
            carousel = next
        }
        assertEquals(listOf("p3", "p2", "p1", "p3"), jumped)
        assertEquals(2, carousel.ordinal(3))
    }

    @Test
    fun pinnedCarouselClampsAndSegments() {
        val carousel = V4PinnedCarousel(position = 9)
        assertEquals("only", carousel.current(listOf("only")))
        assertEquals(1, carousel.ordinal(1))
        assertNull(V4PinnedCarousel().advance(emptyList<String>()).first)
        assertEquals(4, V4PinnedCarousel().segmentCount(7))
        assertEquals(3, V4PinnedCarousel().activeSegment(7)) // 最新一条：序号 7 → 第 4 段
        assertEquals(0, V4PinnedCarousel(position = 6).activeSegment(7)) // 最早一条
        assertEquals(1, V4PinnedCarousel().segmentCount(1))
    }

    // endregion

    // region 搜索

    @Test
    fun searchResultsNewestFirstAndStepping() {
        val older = message(id = "o", minutes = 1)
        val newer = message(id = "n", minutes = 5)
        val middle = message(id = "m", minutes = 3)
        var state = V4ChatSearchState().withQuery("pedido")
        assertEquals(V4ChatSearchState.Status.Searching, state.status)
        state = state.applyResults(listOf(older, newer, middle, newer), "pedido")
        assertEquals(listOf("n", "m", "o"), state.resultIds)
        assertEquals("n", state.currentId)
        assertEquals(V4ChatSearchState.Status.Position(1, 3), state.status)
        assertFalse(state.canGoNewer)
        state = state.older().older()
        assertEquals("o", state.currentId)
        assertFalse(state.canGoOlder)
        assertEquals(state, state.older())
        state = state.newer()
        assertEquals("m", state.currentId)
    }

    @Test
    fun searchStatusPromptAndNone() {
        assertEquals(V4ChatSearchState.Status.Prompt, V4ChatSearchState().status)
        val none = V4ChatSearchState().withQuery("zzz").applyResults(emptyList(), "zzz")
        assertEquals(V4ChatSearchState.Status.None, none.status)
        // 输入变了、新结果未到：仍是“正在搜索”
        assertEquals(V4ChatSearchState.Status.Searching, none.withQuery("zzzz").status)
    }

    @Test
    fun highlightIgnoresCaseAndAccents() {
        assertEquals(listOf(0..5, 17..22), v4SearchHighlightRanges("Pedido listo, el PEDIDO llega", "pedido"))
        assertEquals(listOf(4..7), v4SearchHighlightRanges("¿La guía?", "guia"))
        assertEquals(listOf(4..7), v4SearchHighlightRanges("¿La guía?", "GUIA"))
        assertTrue(v4SearchHighlightRanges("hola", " ").isEmpty())
        assertTrue(v4SearchHighlightRanges("", "a").isEmpty())
    }

    // endregion

    // region 转发

    @Test
    fun forwardPlanKeepsMessageOrderAndAppendsNotePerTarget() {
        val plan = v4ForwardPlan(listOf("t1", "t2"), listOf("m1", "m2"), " nota ")
        assertEquals(
            listOf(
                listOf(V4ForwardStep.Forward("t1", "m1"), V4ForwardStep.Forward("t1", "m2"), V4ForwardStep.Note("t1", "nota")),
                listOf(V4ForwardStep.Forward("t2", "m1"), V4ForwardStep.Forward("t2", "m2"), V4ForwardStep.Note("t2", "nota")),
            ),
            plan,
        )
        assertTrue(v4ForwardPlan(listOf("t1"), listOf("m1"), "  ").single().none { it is V4ForwardStep.Note })
        assertTrue(v4ForwardPlan(listOf("t1"), listOf("m1"), null).single().none { it is V4ForwardStep.Note })
    }

    @Test
    fun chronologicalOrderSortsByTimeThenId() {
        val list = listOf(message(id = "b", minutes = 1), message(id = "a", minutes = 1), message(id = "c", minutes = 0))
        assertEquals(listOf("c", "a", "b"), v4ChronologicalOrder(list).map { it.id })
    }

    private fun summary(id: String) = ChatSummary(roomId = id, title = id, roomType = ChatRoomType.Direct, lastMessagePreview = "", updatedAt = base)

    @Test
    fun forwardViewModelForwardsEachMessageThenNotePerTarget() = runTest {
        val calls = mutableListOf<String>()
        val repository =
            object : ChatRepository by InMemoryChatRepository() {
                override val chats = flowOf(listOf(summary("t1"), summary("t2")))

                override suspend fun refreshChats() = Unit

                override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
                    calls += "fwd:$targetRoomId:$originalMessageId"
                    return null
                }
            }
        val model =
            MessageForwardViewModel(repository, "source", listOf("m1", "m2"), "preview", noteSender = { target, text -> calls += "note:$target:$text" })
        advanceUntilIdle()
        assertTrue(model.supportsNote)
        model.toggleTarget("t1")
        model.toggleTarget("t2")
        model.onNoteChange("mira")
        model.submit()
        advanceUntilIdle()
        assertEquals(
            listOf("fwd:t1:m1", "fwd:t1:m2", "note:t1:mira", "fwd:t2:m1", "fwd:t2:m2", "note:t2:mira"),
            calls,
        )
        assertTrue(model.uiState.value.completed)
        assertEquals(2, model.uiState.value.forwardedCount)
    }

    @Test
    fun forwardViewModelKeepsFailedTargetsSelectedAndSkipsTheirNote() = runTest {
        val calls = mutableListOf<String>()
        val repository =
            object : ChatRepository by InMemoryChatRepository() {
                override val chats = flowOf(listOf(summary("t1"), summary("t2")))

                override suspend fun refreshChats() = Unit

                override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
                    if (targetRoomId == "t1" && originalMessageId == "m2") error("sin permiso")
                    calls += "fwd:$targetRoomId:$originalMessageId"
                    return null
                }
            }
        val model = MessageForwardViewModel(repository, "source", listOf("m1", "m2"), "preview", noteSender = { target, _ -> calls += "note:$target" })
        advanceUntilIdle()
        model.toggleTarget("t1")
        model.toggleTarget("t2")
        model.onNoteChange("x")
        model.submit()
        advanceUntilIdle()
        assertEquals(listOf("fwd:t1:m1", "fwd:t2:m1", "fwd:t2:m2", "note:t2"), calls)
        assertFalse(model.uiState.value.completed)
        assertEquals(setOf("t1"), model.uiState.value.selectedRoomIds)
        assertEquals(1, model.uiState.value.forwardedCount)
        assertEquals("sin permiso", model.uiState.value.errorMessage)
    }

    @Test
    fun forwardViewModelWithoutNoteSenderIgnoresNote() = runTest {
        val calls = mutableListOf<String>()
        val repository =
            object : ChatRepository by InMemoryChatRepository() {
                override val chats = flowOf(listOf(summary("t1")))

                override suspend fun refreshChats() = Unit

                override suspend fun forwardMessage(targetRoomId: String, originalMessageId: String): ChatMessage? {
                    calls += originalMessageId
                    return null
                }
            }
        val model = MessageForwardViewModel(repository, "source", listOf("m1"), "preview")
        advanceUntilIdle()
        assertFalse(model.supportsNote)
        model.toggleTarget("t1")
        model.onNoteChange("ignorada")
        model.submit()
        advanceUntilIdle()
        assertEquals(listOf("m1"), calls)
        assertTrue(model.uiState.value.completed)
    }

    // endregion
}
