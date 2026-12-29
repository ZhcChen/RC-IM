package com.redcode.im.androidapp.feature

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.preferences.TranslationConsentStore
import com.redcode.im.androidapp.data.translation.TranslationFailure
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.data.translation.TranslationResult
import com.redcode.im.androidapp.feature.chat.AutoTranslateCandidate
import com.redcode.im.androidapp.feature.chat.MessageTranslationController
import com.redcode.im.androidapp.feature.chat.TranslationPhase
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.advanceUntilIdle
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

private class FakeTranslationRepository : TranslationRepository {
    var available: Boolean = true
    var availabilityFailure: TranslationFailure? = null
    val calls = mutableListOf<Triple<String, TranslationLanguage, TranslationLanguage>>()
    val results = ArrayDeque<Any>()
    var gate: CompletableDeferred<Unit>? = null

    override suspend fun isAvailable(): Boolean {
        availabilityFailure?.let { throw it }
        return available
    }

    override suspend fun translate(
        text: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
    ): TranslationResult {
        calls += Triple(text, source, target)
        gate?.await()
        return when (val next = results.removeFirstOrNull()) {
            null -> TranslationResult("T(${text})", source, target)
            is Throwable -> throw next
            is String -> TranslationResult(next, source, target)
            else -> error("未知脚本")
        }
    }
}

private class FakeConsentStore(initial: Boolean = false) : TranslationConsentStore {
    private val state = MutableStateFlow(initial)
    override val translationDisclosureAccepted: Flow<Boolean> = state

    override suspend fun setTranslationDisclosureAccepted(accepted: Boolean) {
        state.value = accepted
    }

    val value: Boolean get() = state.value
}

private fun message(
    text: String,
    id: String = "m1",
    deleted: Boolean = false,
    parts: List<MessagePart> = emptyList(),
) =
    ChatMessage(
        id = id,
        roomId = "room-1",
        senderId = "user-other",
        senderName = "Other",
        text = text,
        status = MessageStatus.Sent,
        createdAt = Instant.parse("2026-11-03T00:00:00Z"),
        isDeleted = deleted,
        parts = parts,
    )

@OptIn(kotlinx.coroutines.ExperimentalCoroutinesApi::class)
class MessageTranslationControllerTest {
    private fun TestScope.controller(
        repository: FakeTranslationRepository = FakeTranslationRepository(),
        consent: FakeConsentStore = FakeConsentStore(initial = true),
        e2ee: () -> Boolean = { false },
    ) = MessageTranslationController(repository, consent, this, e2ee)

    @Test
    fun availability_followsServerStatus_failureKeepsEntryButExplicitUnavailableHides() = runTest {
        val repository = FakeTranslationRepository()
        val controller = controller(repository)
        assertFalse("未查询前不显示入口", controller.state.value.available)

        controller.refreshAvailability()
        advanceUntilIdle()
        assertTrue(controller.state.value.available)

        repository.available = false
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        assertFalse(controller.state.value.available)

        repository.available = true
        repository.availabilityFailure = TranslationFailure(TranslationFailureKind.Network)
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        assertFalse(controller.state.value.available)
        assertTrue("查询失败（网络）只是没查到：菜单仍显示翻译", controller.state.value.menuOffered)
        assertTrue(controller.canOffer(message("你好")))

        // 服务端明确未启用 / E2EE：隐藏。
        repository.availabilityFailure = TranslationFailure(TranslationFailureKind.Disabled)
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        assertFalse(controller.state.value.menuOffered)
        assertFalse(controller.canOffer(message("你好")))

        repository.availabilityFailure = null
        repository.available = false
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        assertFalse("服务端明确 available=false：隐藏", controller.state.value.menuOffered)
    }

    @Test
    fun availabilityFailure_clickingTranslateNotifiesAndRechecks_E2eeStillHides() = runTest {
        var now = 0L
        val repository = FakeTranslationRepository().apply { availabilityFailure = TranslationFailure(TranslationFailureKind.Network) }
        var e2ee = false
        val controller = MessageTranslationController(repository, FakeConsentStore(true), this, { e2ee }, clock = { now })
        controller.refreshAvailability()
        advanceUntilIdle()

        // 点击翻译：返回 false（界面提示稍后重试）并立即重查；服务恢复后下一次点击放行。
        repository.availabilityFailure = null
        assertFalse(controller.beginTranslateOrNotifyUnavailable())
        advanceUntilIdle()
        assertTrue(controller.state.value.available)
        assertFalse(controller.state.value.availabilityUnknown)
        assertTrue(controller.beginTranslateOrNotifyUnavailable())

        // 失败后较短间隔（10 秒）内不重复查询，之后可重查。
        repository.availabilityFailure = TranslationFailure(TranslationFailureKind.Network)
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        repository.availabilityFailure = null
        now = 5_000
        controller.refreshAvailability()
        advanceUntilIdle()
        assertTrue(controller.state.value.availabilityUnknown)
        now = 11_000
        controller.refreshAvailability()
        advanceUntilIdle()
        assertTrue(controller.state.value.available)

        // 失败入口显示的同时 E2EE 仍隐藏。
        repository.availabilityFailure = TranslationFailure(TranslationFailureKind.Network)
        controller.refreshAvailability(force = true)
        advanceUntilIdle()
        assertTrue(controller.canOffer(message("你好")))
        e2ee = true
        assertFalse(controller.canOffer(message("你好")))
    }

    @Test
    fun availabilityFailure_doesNotTriggerAutoTranslate() = runTest {
        val repository = FakeTranslationRepository().apply { availabilityFailure = TranslationFailure(TranslationFailureKind.Network) }
        val controller = controller(repository)
        controller.refreshAvailability()
        advanceUntilIdle()

        controller.autoTranslate(
            listOf(AutoTranslateCandidate(message("你好"), TranslationLanguage.En, TranslationLanguage.Zh)),
        )
        advanceUntilIdle()

        assertTrue("可用性未知时不自动发送文字去翻译", repository.calls.isEmpty())
    }

    @Test
    fun canOffer_hidesEntryWhenTranslationDoesNotApply() = runTest {
        val repository = FakeTranslationRepository()
        val controller = controller(repository)
        assertFalse("服务端不可用时不显示", controller.canOffer(message("你好")))

        controller.refreshAvailability()
        advanceUntilIdle()
        assertTrue(controller.canOffer(message("你好")))
        assertFalse(controller.canOffer(message("👍")))
        assertFalse(controller.canOffer(message("12345")))
        assertFalse(controller.canOffer(message("https://example.com")))
        assertFalse(controller.canOffer(message("   ")))
        assertFalse(controller.canOffer(message("你好", deleted = true)))
        assertFalse(
            controller.canOffer(message("投票", parts = listOf(MessagePart(0, MessagePartType.Text, pollId = "poll-1")))),
        )
    }

    @Test
    fun canOffer_hiddenInEndToEndEncryptedMode() = runTest {
        var e2ee = false
        val controller = controller(e2ee = { e2ee })
        controller.refreshAvailability()
        advanceUntilIdle()
        assertTrue(controller.canOffer(message("你好")))

        e2ee = true

        assertFalse(controller.canOffer(message("你好")))
    }

    @Test
    fun attachmentMessages_translateOnlyTheCaptionNeverTheFileName() = runTest {
        val repository = FakeTranslationRepository()
        val controller = controller(repository)
        controller.refreshAvailability()
        advanceUntilIdle()
        val file = MessagePart(0, MessagePartType.File, attachment = MessageAttachment(key = "k/1", name = "合同终稿.pdf"))
        val fileOnly = message("[文件]", parts = listOf(file))
        val withCaption = message("请看一下", id = "m2", parts = listOf(file))

        assertFalse("只有附件占位的消息没有可翻译文字", controller.canOffer(fileOnly))
        assertTrue(controller.canOffer(withCaption))
        controller.request(withCaption, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertEquals(listOf("请看一下"), repository.calls.map { it.first })
    }

    @Test
    fun request_runsLoadingThenSuccessAndStoresResultPerMessage() = runTest {
        val repository = FakeTranslationRepository().apply { results += "Hello" }
        repository.gate = CompletableDeferred()
        val controller = controller(repository)
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()
        assertEquals(TranslationPhase.Loading, controller.translationFor(msg)?.phase)

        repository.gate!!.complete(Unit)
        advanceUntilIdle()

        val item = controller.translationFor(msg)!!
        assertEquals(TranslationPhase.Success, item.phase)
        assertEquals("Hello", item.text)
        assertEquals(TranslationLanguage.En, item.target)
        assertFalse(item.collapsed)
    }

    @Test
    fun failureIsShownAndRetryReusesTheSamePair() = runTest {
        val repository =
            FakeTranslationRepository().apply {
                results += TranslationFailure(TranslationFailureKind.Upstream, code = "translation.upstream_busy")
                results += "Hola"
            }
        val controller = controller(repository)
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.Es)
        advanceUntilIdle()
        val failed = controller.translationFor(msg)!!
        assertEquals(TranslationPhase.Failed, failed.phase)
        assertEquals(TranslationFailureKind.Upstream, failed.failure)

        controller.retry(msg.id)
        advanceUntilIdle()

        assertEquals("Hola", controller.translationFor(msg)?.text)
        assertEquals(2, repository.calls.size)
        assertEquals(TranslationLanguage.Es, repository.calls.last().third)
    }

    @Test
    fun disabledOrE2eeFailureHidesTheEntryGlobally() = runTest {
        val repository =
            FakeTranslationRepository().apply {
                results += TranslationFailure(TranslationFailureKind.Disabled, code = "translation.disabled")
            }
        val controller = controller(repository)
        controller.refreshAvailability()
        advanceUntilIdle()
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertFalse(controller.state.value.available)
        assertFalse(controller.canOffer(message("再来一条", id = "m2")))
    }

    @Test
    fun e2eeRuntimeBlocksTheRequestBeforeAnythingIsSent() = runTest {
        val repository = FakeTranslationRepository()
        val controller = controller(repository, e2ee = { true })
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertTrue(repository.calls.isEmpty())
        assertEquals(TranslationFailureKind.E2eeDisabled, controller.translationFor(msg)?.failure)
        assertFalse(controller.state.value.available)
    }

    @Test
    fun firstUse_requiresDisclosureBeforeAnythingIsSent() = runTest {
        val repository = FakeTranslationRepository().apply { results += "Hello" }
        val consent = FakeConsentStore(initial = false)
        val controller = controller(repository, consent)
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertTrue("确认前不发请求", repository.calls.isEmpty())
        val pending = controller.state.value.pendingDisclosure!!
        assertEquals(msg.id, pending.messageId)
        assertFalse(consent.value)

        controller.confirmDisclosure()
        advanceUntilIdle()

        assertTrue(consent.value)
        assertNull(controller.state.value.pendingDisclosure)
        assertTrue(controller.state.value.disclosureAccepted)
        assertEquals("Hello", controller.translationFor(msg)?.text)
        assertEquals(listOf("你好"), repository.calls.map { it.first })
    }

    @Test
    fun firstUse_decliningSendsNothingAndKeepsConsentUnset() = runTest {
        val repository = FakeTranslationRepository()
        val consent = FakeConsentStore(initial = false)
        val controller = controller(repository, consent)
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()
        controller.dismissDisclosure()
        advanceUntilIdle()

        assertTrue(repository.calls.isEmpty())
        assertNull(controller.state.value.pendingDisclosure)
        assertFalse(consent.value)
        assertNull(controller.translationFor(msg))
    }

    @Test
    fun afterConsent_laterRequestsGoStraightThrough() = runTest {
        val repository = FakeTranslationRepository()
        val controller = controller(repository, FakeConsentStore(initial = true))

        controller.request(message("你好"), TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertNull(controller.state.value.pendingDisclosure)
        assertEquals(1, repository.calls.size)
    }

    @Test
    fun collapseHidesTheTranslationWithoutDroppingIt() = runTest {
        val controller = controller()
        val msg = message("你好")
        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        controller.toggleCollapsed(msg.id)
        assertTrue(controller.translationFor(msg)!!.collapsed)
        assertEquals("T(你好)", controller.translationFor(msg)?.text)

        controller.toggleCollapsed(msg.id)
        assertFalse(controller.translationFor(msg)!!.collapsed)
    }

    @Test
    fun editedMessageDoesNotShowAStaleTranslation() = runTest {
        val controller = controller()
        controller.request(message("你好"), TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()

        assertNull(controller.translationFor(message("你好呀")))
    }

    @Test
    fun requestingAgainForTheSameMessageSupersedesTheEarlierOne() = runTest {
        val repository = FakeTranslationRepository()
        repository.gate = CompletableDeferred()
        // 第一次请求在拿到结果前就被取消，只有第二次会消费这条结果。
        repository.results += "Hola"
        val controller = controller(repository)
        val msg = message("你好")

        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.En)
        advanceUntilIdle()
        controller.request(msg, TranslationLanguage.Zh, TranslationLanguage.Es)
        advanceUntilIdle()
        repository.gate!!.complete(Unit)
        advanceUntilIdle()

        val item = controller.translationFor(msg)!!
        assertEquals(TranslationLanguage.Es, item.target)
        assertEquals("Hola", item.text)
    }

    // ---- 接收自动翻译（019 FR-030）----

    private fun candidate(msg: ChatMessage) =
        AutoTranslateCandidate(msg, TranslationLanguage.En, TranslationLanguage.Zh)

    private fun TestScope.availableController(
        repository: FakeTranslationRepository,
        consent: FakeConsentStore = FakeConsentStore(initial = true),
        e2ee: () -> Boolean = { false },
    ): MessageTranslationController {
        val controller = controller(repository, consent, e2ee)
        controller.refreshAvailability()
        advanceUntilIdle()
        return controller
    }

    @Test
    fun autoTranslate_translatesOncePerMessageAndNeverRetriesAfterFailureOrCollapse() = runTest {
        val repository = FakeTranslationRepository()
        repository.results += TranslationFailure(TranslationFailureKind.Upstream)
        val controller = availableController(repository)
        val failing = message("see you", id = "a")
        val ok = message("good morning", id = "b")

        controller.autoTranslate(listOf(candidate(failing), candidate(ok)))
        advanceUntilIdle()
        assertNull("失败静默丢弃，不留错误状态", controller.translationFor(failing))
        assertEquals("T(good morning)", controller.translationFor(ok)?.text)
        assertEquals(2, repository.calls.size)

        // 同一批候选再来一遍（消息列表每次变化都会重算）：不重试失败的，也不重复翻译成功的。
        controller.autoTranslate(listOf(candidate(failing), candidate(ok)))
        advanceUntilIdle()
        assertEquals(2, repository.calls.size)

        // 收起译文：消息仍有记录，不会被再次自动翻译。
        controller.toggleCollapsed("b")
        controller.autoTranslate(listOf(candidate(ok)))
        advanceUntilIdle()
        assertEquals(2, repository.calls.size)
        assertTrue(controller.translationFor(ok)!!.collapsed)
    }

    @Test
    fun autoTranslate_editedMessageIsTranslatedAgain_andInFlightIsNotDuplicated() = runTest {
        val repository = FakeTranslationRepository()
        repository.gate = CompletableDeferred()
        val controller = availableController(repository)
        val original = message("see you", id = "a")

        controller.autoTranslate(listOf(candidate(original)))
        advanceUntilIdle()
        controller.autoTranslate(listOf(candidate(original)))
        advanceUntilIdle()
        assertEquals("在途时不重复提交", 1, repository.calls.size)
        repository.gate!!.complete(Unit)
        advanceUntilIdle()

        val edited = message("see you later", id = "a")
        controller.autoTranslate(listOf(candidate(edited)))
        advanceUntilIdle()
        assertEquals(2, repository.calls.size)
        assertEquals("T(see you later)", controller.translationFor(edited)?.text)
    }

    @Test
    fun autoTranslate_sendsNothingWithoutConsent_andResumesAfterConsent() = runTest {
        val repository = FakeTranslationRepository()
        val consent = FakeConsentStore(initial = false)
        val controller = availableController(repository, consent)
        val msg = message("see you", id = "a")

        controller.autoTranslate(listOf(candidate(msg)))
        advanceUntilIdle()
        assertTrue(repository.calls.isEmpty())

        consent.setTranslationDisclosureAccepted(true)
        controller.autoTranslate(listOf(candidate(msg)))
        advanceUntilIdle()
        assertEquals(1, repository.calls.size)
        assertEquals("T(see you)", controller.translationFor(msg)?.text)
    }

    @Test
    fun autoTranslate_stopsWhenServiceDisabledOrEndToEnd() = runTest {
        val repository = FakeTranslationRepository()
        repository.results += TranslationFailure(TranslationFailureKind.Disabled)
        val controller = availableController(repository)
        controller.autoTranslate(listOf(candidate(message("see you", id = "a"))))
        advanceUntilIdle()
        assertFalse("服务端未启用：整体停用入口", controller.state.value.available)
        controller.autoTranslate(listOf(candidate(message("another one", id = "b"))))
        advanceUntilIdle()
        assertEquals(1, repository.calls.size)

        val e2eeRepository = FakeTranslationRepository()
        val e2eeController = availableController(e2eeRepository, e2ee = { true })
        e2eeController.autoTranslate(listOf(candidate(message("see you", id = "a"))))
        advanceUntilIdle()
        assertTrue(e2eeRepository.calls.isEmpty())
    }
}
