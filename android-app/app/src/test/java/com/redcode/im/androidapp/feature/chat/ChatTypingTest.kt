package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.realtime.TypingUpdate
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** D14“正在输入”：本人上报（节流 / 停止 / 隐私开关 / 断线重试）与对方状态（有效期 / 过滤 / 清空）。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatTypingTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    private class Sent {
        val calls = mutableListOf<Boolean>()
        var accepted = true

        fun send(typing: Boolean): Boolean {
            calls += typing
            return accepted
        }
    }

    private fun TestScope.reporter(sent: Sent, enabled: () -> Boolean = { true }) =
        TypingReporter(backgroundScope, enabled, sent::send, clock = { testScheduler.currentTime })

    @Test
    fun reporter_sendsTrueThrottledAtThreeSeconds() =
        runTest {
            val sent = Sent()
            val reporter = reporter(sent)
            reporter.onTextChanged("h")
            reporter.onTextChanged("he")
            assertEquals(listOf(true), sent.calls)

            advanceTimeBy(2_900)
            reporter.onTextChanged("hel")
            assertEquals(listOf(true), sent.calls)

            advanceTimeBy(100)
            reporter.onTextChanged("hell")
            assertEquals(listOf(true, true), sent.calls)
        }

    @Test
    fun reporter_sendsFalseAfterFiveSecondsIdleOnlyOnce() =
        runTest {
            val sent = Sent()
            val reporter = reporter(sent)
            reporter.onTextChanged("a")
            advanceTimeBy(4_900)
            runCurrent()
            assertEquals(listOf(true), sent.calls)
            // 期间继续输入会重新计时。
            reporter.onTextChanged("ab")
            advanceTimeBy(4_900)
            runCurrent()
            assertEquals(listOf(true, true), sent.calls)
            advanceTimeBy(200)
            runCurrent()
            assertEquals(listOf(true, true, false), sent.calls)
            advanceTimeBy(30_000)
            runCurrent()
            reporter.stop()
            assertEquals(listOf(true, true, false), sent.calls)
        }

    @Test
    fun reporter_blankTextAndExplicitStopSendFalseOnlyIfReported() =
        runTest {
            val sent = Sent()
            val reporter = reporter(sent)
            reporter.onTextChanged("   ")
            reporter.stop()
            assertTrue(sent.calls.isEmpty())

            reporter.onTextChanged("a")
            reporter.onTextChanged("")
            assertEquals(listOf(true, false), sent.calls)

            reporter.onTextChanged("b")
            reporter.stop()
            reporter.stop()
            assertEquals(listOf(true, false, true, false), sent.calls)
        }

    @Test
    fun reporter_privacyOffSendsNothing_andTogglingBackResumes() =
        runTest {
            val sent = Sent()
            var enabled = false
            val reporter = reporter(sent) { enabled }
            reporter.onTextChanged("a")
            advanceTimeBy(10_000)
            runCurrent()
            reporter.stop()
            assertTrue(sent.calls.isEmpty())

            enabled = true
            reporter.onTextChanged("ab")
            assertEquals(listOf(true), sent.calls)
        }

    @Test
    fun reporter_privacyTurnedOffWhileTyping_sendsOneFalse() =
        runTest {
            val sent = Sent()
            var enabled = true
            val reporter = reporter(sent) { enabled }
            reporter.onTextChanged("a")
            enabled = false
            reporter.onTextChanged("ab")
            reporter.onTextChanged("abc")
            reporter.stop()
            assertEquals(listOf(true, false), sent.calls)
        }

    @Test
    fun reporter_disconnectedSendIsNotRecordedAndRetriesOnNextKeystroke() =
        runTest {
            val sent = Sent().also { it.accepted = false }
            val reporter = reporter(sent)
            reporter.onTextChanged("a")
            reporter.onTextChanged("ab")
            // 两次都没送达：不节流，也不会补发 false。
            assertEquals(listOf(true, true), sent.calls)
            reporter.stop()
            assertEquals(listOf(true, true), sent.calls)

            sent.accepted = true
            reporter.onTextChanged("abc")
            assertEquals(listOf(true, true, true), sent.calls)
            reporter.stop()
            assertEquals(listOf(true, true, true, false), sent.calls)
        }

    private fun update(user: String, typing: Boolean, expires: Long = 6_000, room: String = ROOM) = TypingUpdate(room, user, typing, expires)

    @Test
    fun tracker_expiresAfterServerTtlAndRefreshExtendsIt() =
        runTest {
            val tracker = PeerTypingTracker(backgroundScope, ROOM, ME)
            tracker.apply(update("u1", true))
            assertEquals(listOf("u1"), tracker.typingUserIds.value)

            advanceTimeBy(5_000)
            tracker.apply(update("u1", true))
            advanceTimeBy(5_000)
            runCurrent()
            assertEquals(listOf("u1"), tracker.typingUserIds.value)

            advanceTimeBy(1_100)
            runCurrent()
            assertTrue(tracker.typingUserIds.value.isEmpty())
        }

    @Test
    fun tracker_capsExcessiveTtlAtFifteenSeconds() =
        runTest {
            val tracker = PeerTypingTracker(backgroundScope, ROOM, ME)
            tracker.apply(update("u1", true, expires = 600_000))
            advanceTimeBy(14_900)
            runCurrent()
            assertEquals(listOf("u1"), tracker.typingUserIds.value)
            advanceTimeBy(200)
            runCurrent()
            assertTrue(tracker.typingUserIds.value.isEmpty())
        }

    @Test
    fun tracker_missingTtlUsesDefaultAndFalseRemovesImmediately() =
        runTest {
            val tracker = PeerTypingTracker(backgroundScope, ROOM, ME)
            tracker.apply(update("u1", true, expires = 0))
            tracker.apply(update("u2", true, expires = 2_000))
            assertEquals(listOf("u1", "u2"), tracker.typingUserIds.value)

            advanceTimeBy(2_100)
            runCurrent()
            assertEquals(listOf("u1"), tracker.typingUserIds.value)

            tracker.apply(update("u1", false, expires = 0))
            assertTrue(tracker.typingUserIds.value.isEmpty())
            // 已被“停止”取消的到期任务不能再次触发出错。
            advanceTimeBy(10_000)
            runCurrent()
            assertTrue(tracker.typingUserIds.value.isEmpty())
        }

    @Test
    fun tracker_ignoresSelfAndOtherRooms_andClearEmptiesAll() =
        runTest {
            val tracker = PeerTypingTracker(backgroundScope, ROOM, ME)
            tracker.apply(update(ME, true))
            tracker.apply(update("u1", true, room = "other"))
            assertTrue(tracker.typingUserIds.value.isEmpty())

            tracker.apply(update("u1", true))
            tracker.apply(update("u2", true))
            tracker.clear()
            assertTrue(tracker.typingUserIds.value.isEmpty())
            advanceTimeBy(10_000)
            runCurrent()
            assertTrue(tracker.typingUserIds.value.isEmpty())
        }

    @Test
    fun subtitle_privateShowsPlain_groupAddsNamesWithOverflowAndFallsBackWithoutNames() {
        val named = { token: String -> "$token 正在输入…" }
        fun sub(names: List<String>, count: Int, group: Boolean) = typingSubtitle(names, count, group, "正在输入…", named)
        assertNull(sub(emptyList(), 0, group = true))
        assertEquals("正在输入…", sub(listOf("Ana"), 1, group = false))
        assertEquals("Ana 正在输入…", sub(listOf("Ana"), 1, group = true))
        assertEquals("Ana, Bob 正在输入…", sub(listOf("Ana", "Bob"), 2, group = true))
        assertEquals("Ana, Bob +2 正在输入…", sub(listOf("Ana", "Bob", "Cy", "Di"), 4, group = true))
        // 名字解析不到：退回不带名字；只解析到一部分：未解析的计入 +N。
        assertEquals("正在输入…", sub(emptyList(), 2, group = true))
        assertEquals("Ana +1 正在输入…", sub(listOf("Ana"), 2, group = true))
    }

    @Test
    fun typingUpdate_parsesServerPayloadAndRejectsMalformed() {
        fun parse(json: String) = TypingUpdate.from(Json.parseToJsonElement(json).jsonObject)
        assertEquals(
            TypingUpdate("r", "u", true, 6000),
            parse("""{"type":"typing_update","room_id":"r","user_id":"u","is_typing":true,"expires_in_ms":6000}"""),
        )
        assertEquals(TypingUpdate("r", "u", false, 0), parse("""{"room_id":"r","user_id":"u","is_typing":false}"""))
        assertNull(parse("""{"room_id":"r","is_typing":true}"""))
        assertNull(parse("""{"room_id":"r","user_id":"u"}"""))
        assertNull(parse("""{"room_id":" ","user_id":"u","is_typing":true}"""))
    }

    // ---- ViewModel 集成 ----

    private class Rig(val viewModel: ChatDetailViewModel, val sent: Sent, val updates: MutableSharedFlow<TypingUpdate>, val enabled: MutableStateFlow<Boolean>, val reconnects: MutableSharedFlow<Unit>)

    private fun TestScope.rig(enabledInitially: Boolean = true): Rig {
        val sent = Sent()
        val updates = MutableSharedFlow<TypingUpdate>(extraBufferCapacity = 8)
        val enabled = MutableStateFlow(enabledInitially)
        val reconnects = MutableSharedFlow<Unit>(extraBufferCapacity = 4)
        val viewModel =
            ChatDetailViewModel(
                InMemoryChatRepository(),
                ROOM,
                ME,
                "Me",
                clock = { java.time.Instant.ofEpochMilli(testScheduler.currentTime) },
                typingUpdates = updates,
                typingSender = { _, typing -> sent.send(typing) },
                typingEnabled = enabled,
                typingReconnects = reconnects,
            )
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()
        return Rig(viewModel, sent, updates, enabled, reconnects)
    }

    /** 模拟用户在输入框打字：写入后需要应用快照通知，`snapshotFlow` 才会收到（生产里由 Compose 帧完成）。 */
    private fun type(viewModel: ChatDetailViewModel, text: String) {
        viewModel.onDraftChange(text)
        androidx.compose.runtime.snapshots.Snapshot.sendApplyNotifications()
    }

    @Test
    fun viewModel_typingReportedThenStoppedOnSendAndLeave() =
        runTest {
            val rig = rig()
            type(rig.viewModel, "hola")
            runCurrent()
            assertEquals(listOf(true), rig.sent.calls)

            assertTrue(rig.viewModel.sendDraft())
            runCurrent()
            assertEquals(listOf(true, false), rig.sent.calls)

            type(rig.viewModel, "otra")
            runCurrent()
            assertEquals(listOf(true, false, true), rig.sent.calls)
            rig.viewModel.onConversationLeft()
            assertEquals(listOf(true, false, true, false), rig.sent.calls)
        }

    @Test
    fun viewModel_privacyOffNeverSends_andDraftRestoreIsNotTyping() =
        runTest {
            val rig = rig(enabledInitially = false)
            type(rig.viewModel, "hola")
            runCurrent()
            advanceTimeBy(10_000)
            runCurrent()
            assertTrue(rig.sent.calls.isEmpty())

            rig.enabled.value = true
            runCurrent()
            // 清空输入框不是“停止输入”事件，因为从未上报过。
            type(rig.viewModel, "")
            runCurrent()
            assertTrue(rig.sent.calls.isEmpty())
        }

    @Test
    fun viewModel_clearingComposerSendsStopAndClosingStopsToo() =
        runTest {
            val rig = rig()
            type(rig.viewModel, "hola")
            runCurrent()
            type(rig.viewModel, "")
            runCurrent()
            assertEquals(listOf(true, false), rig.sent.calls)

            type(rig.viewModel, "x")
            runCurrent()
            rig.viewModel.close()
            assertEquals(listOf(true, false, true, false), rig.sent.calls)
        }

    @Test
    fun viewModel_privacyTurnedOffMidTyping_sendsFalse_andPeerDisplayIsUnaffected() =
        runTest {
            val rig = rig()
            type(rig.viewModel, "hola")
            runCurrent()
            rig.enabled.value = false
            runCurrent()
            assertEquals(listOf(true, false), rig.sent.calls)

            // 本人关闭输入状态不影响看到对方在输入。
            rig.updates.emit(update("u1", true))
            runCurrent()
            assertEquals(listOf("u1"), rig.viewModel.uiState.value.typingUserIds)
        }

    @Test
    fun viewModel_reconnectStopsOwnTypingAndClearsPeers() =
        runTest {
            val rig = rig()
            type(rig.viewModel, "hola")
            rig.updates.emit(update("u1", true))
            runCurrent()
            rig.reconnects.emit(Unit)
            runCurrent()
            assertEquals(listOf(true, false), rig.sent.calls)
            assertTrue(rig.viewModel.uiState.value.typingUserIds.isEmpty())
        }

    @Test
    fun viewModel_showsPeerTypingUntilExpiry() =
        runTest {
            val rig = rig()
            rig.updates.emit(update("u1", true, expires = 3_000))
            rig.updates.emit(update(ME, true))
            rig.updates.emit(update("u9", true, room = "other"))
            runCurrent()
            assertEquals(listOf("u1"), rig.viewModel.uiState.value.typingUserIds)

            advanceTimeBy(3_100)
            runCurrent()
            assertTrue(rig.viewModel.uiState.value.typingUserIds.isEmpty())

            rig.updates.emit(update("u1", true))
            runCurrent()
            rig.viewModel.onConversationLeft()
            runCurrent()
            assertTrue(rig.viewModel.uiState.value.typingUserIds.isEmpty())
        }

    private companion object {
        const val ROOM = "room-1"
        const val ME = "me"
    }
}
