package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.MainDispatcherRule
import com.redcode.im.androidapp.core.model.AppSettings
import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessageRuntimeSettings
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.chat.ChatRepository
import com.redcode.im.androidapp.data.chat.InMemoryChatRepository
import com.redcode.im.androidapp.data.entitlements.AccountEntitlements
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.SendTranslationTier
import com.redcode.im.androidapp.data.preferences.InMemoryUserPreferenceStore
import com.redcode.im.androidapp.data.settings.InMemorySettingsRepository
import com.redcode.im.androidapp.data.settings.SettingsRepository
import com.redcode.im.androidapp.data.translation.TranslationFailure
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.data.translation.TranslationResult
import com.redcode.im.androidapp.data.usersettings.UserSettings
import java.time.Instant
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.UnconfinedTestDispatcher
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test

/** D37：聊天页发送前翻译（OFF / OPTIONAL / FORCED）与接收自动翻译。 */
@OptIn(ExperimentalCoroutinesApi::class)
class ChatSendTranslationTest {
    @get:Rule
    val mainDispatcherRule = MainDispatcherRule()

    @After
    fun resetEntitlements() {
        AccountEntitlements.update(Entitlements.None)
    }

    private class ScriptedTranslation : TranslationRepository {
        val calls = mutableListOf<Triple<String, TranslationLanguage, TranslationLanguage>>()
        val results = ArrayDeque<Any>()
        var gate: CompletableDeferred<Unit>? = null

        override suspend fun isAvailable(): Boolean = true

        override suspend fun translate(text: String, source: TranslationLanguage, target: TranslationLanguage): TranslationResult {
            calls += Triple(text, source, target)
            gate?.await()
            return when (val next = results.removeFirstOrNull()) {
                null -> TranslationResult("[${target.code}] $text", source, target)
                is Throwable -> throw next
                is String -> TranslationResult(next, source, target)
                else -> error("未知脚本")
            }
        }
    }

    private class Rig(
        val viewModel: ChatDetailViewModel,
        val repository: InMemoryChatRepository,
        val translation: ScriptedTranslation,
        val consent: InMemoryUserPreferenceStore,
    ) {
        val composerText: String get() = viewModel.composerState.text.toString()
        val state: SendTranslationUiState get() = viewModel.sendTranslationState.value
    }

    private val room = "room-general"

    private fun TestScope.rig(
        tier: SendTranslationTier,
        pair: Pair<String, String>? = "zh" to "es",
        settings: UserSettings? = null,
        consentAccepted: Boolean = true,
        e2ee: Boolean = false,
        withRepository: Boolean = true,
        wrap: (InMemoryChatRepository) -> ChatRepository = { it },
    ): Rig {
        AccountEntitlements.update(Entitlements(sendTranslation = tier, sendTranslationDefaultPair = pair))
        val chat = InMemoryChatRepository()
        val translation = ScriptedTranslation()
        val consent = InMemoryUserPreferenceStore()
        if (consentAccepted) kotlinx.coroutines.runBlocking { consent.setTranslationDisclosureAccepted(true) }
        val settingsRepository: SettingsRepository =
            object : SettingsRepository by InMemorySettingsRepository() {
                override val settings: StateFlow<AppSettings> =
                    MutableStateFlow(AppSettings(messageRuntime = MessageRuntimeSettings(contentAuditMode = if (e2ee) "e2ee" else "plaintext")))
            }
        val viewModel =
            ChatDetailViewModel(
                chatRepository = wrap(chat),
                roomId = room,
                currentUserId = "user-me",
                currentUserName = "Me",
                settingsRepository = settingsRepository,
                translationRepository = if (withRepository) translation else null,
                translationConsentStore = consent,
                userSettings = flowOf(settings),
            )
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.sendTranslationState.collect {} }
        runCurrent()
        return Rig(viewModel, chat, translation, consent)
    }

    private fun Rig.sentMessages(): List<String> =
        kotlinx.coroutines.runBlocking { repository.messages(room).first() }
            .filter { it.senderId == "user-me" }
            .map { it.text }

    private fun Rig.sentOriginals(): List<String?> =
        kotlinx.coroutines.runBlocking { repository.messages(room).first() }
            .filter { it.senderId == "user-me" }
            .map { it.originalText }

    private fun Rig.type(text: String) {
        viewModel.onDraftChange(text)
        androidx.compose.runtime.snapshots.Snapshot.sendApplyNotifications()
    }

    @Test
    fun off_sendsOriginalAndOffersNoEntry() =
        runTest {
            val rig = rig(SendTranslationTier.Off)
            assertFalse(rig.state.visible)
            rig.type("你好")
            assertTrue(rig.viewModel.sendDraft())
            runCurrent()
            assertEquals(listOf("你好"), rig.sentMessages())
            assertTrue(rig.translation.calls.isEmpty())
        }

    @Test
    fun forced_translatesThenSendsTranslationBeforeOriginal() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            assertTrue(rig.state.locked)
            rig.type("你好")
            assertTrue(rig.viewModel.sendDraft())
            runCurrent()
            assertEquals(listOf(Triple("你好", TranslationLanguage.Zh, TranslationLanguage.Es)), rig.translation.calls)
            // 对方只收到译文；原文只作为 original_text 留给发送人自己（不再拼进正文）。
            assertEquals(listOf("[es] 你好"), rig.sentMessages())
            assertEquals(listOf<String?>("你好"), rig.sentOriginals())
            assertEquals("", rig.composerText)
            assertFalse(rig.state.busy)
            assertNull(rig.state.failure)
        }

    @Test
    fun forced_withKeepOriginalOffSendsTranslationOnly() =
        runTest {
            val rig = rig(SendTranslationTier.Forced, settings = UserSettings(translateKeepOriginal = false))
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("[es] 你好"), rig.sentMessages())
            assertEquals(listOf<String?>(null), rig.sentOriginals())
        }

    @Test
    fun forced_failureNeverSendsOriginal_keepsDraft_andRetryRecovers() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Network)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()

            assertTrue("失败不能发原文", rig.sentMessages().isEmpty())
            assertEquals("你好", rig.composerText)
            assertEquals(TranslationFailureKind.Network, rig.state.failure)
            assertFalse(rig.state.busy)

            // 恢复：再次发送成功；失败提示随之清除。
            assertTrue(rig.viewModel.sendDraft())
            runCurrent()
            assertEquals(listOf("[es] 你好"), rig.sentMessages())
            assertNull(rig.state.failure)
            assertEquals("", rig.composerText)
        }

    @Test
    fun forced_unexpectedErrorsAreClassifiedAndStillNotSent() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.translation.results += IllegalStateException("boom")
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertTrue(rig.sentMessages().isEmpty())
            assertEquals(TranslationFailureKind.Unknown, rig.state.failure)
        }

    @Test
    fun failureMessageClearsWhenUserEditsTheDraft() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Upstream)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(TranslationFailureKind.Upstream, rig.state.failure)
            // 用户继续编辑（snapshotFlow 收到输入）后，旧的失败提示不再占着输入栏。
            rig.composerTextEdit("你好吗")
            runCurrent()
            assertNull(rig.state.failure)
        }

    private fun Rig.composerTextEdit(text: String) {
        viewModel.composerState.edit { replace(0, length, text) }
        androidx.compose.runtime.snapshots.Snapshot.sendApplyNotifications()
    }

    @Test
    fun optional_followsTheSwitch() =
        runTest {
            val rig = rig(SendTranslationTier.Optional)
            assertTrue(rig.state.visible)
            assertFalse(rig.state.locked)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好"), rig.sentMessages())
            assertTrue(rig.translation.calls.isEmpty())

            rig.viewModel.setSendTranslationOn(true)
            runCurrent()
            rig.type("再见")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好", "[es] 再见"), rig.sentMessages())
        }

    @Test
    fun optional_failureCanBeBypassedBySwitchingOff() =
        runTest {
            val rig = rig(SendTranslationTier.Optional)
            rig.viewModel.setSendTranslationOn(true)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Timeout)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertTrue(rig.sentMessages().isEmpty())
            assertEquals("你好", rig.composerText)

            rig.viewModel.setSendTranslationOn(false)
            runCurrent()
            assertNull(rig.state.failure)
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好"), rig.sentMessages())
        }

    @Test
    fun alreadyInTargetLanguageOrNothingToTranslate_sendsOriginalWithoutRequest() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.type("Hola, ¿cómo estás?")
            rig.viewModel.sendDraft()
            runCurrent()
            rig.type("👍👍")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("Hola, ¿cómo estás?", "👍👍"), rig.sentMessages())
            assertTrue(rig.translation.calls.isEmpty())
        }

    @Test
    fun tooLong_isRejectedWithoutRequestOrSend() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.type("你".repeat(5001))
            assertFalse(rig.viewModel.sendDraft())
            runCurrent()
            assertTrue(rig.sentMessages().isEmpty())
            assertTrue(rig.translation.calls.isEmpty())
            assertEquals(TranslationFailureKind.TextTooLong, rig.state.failure)
            assertEquals(5001, rig.composerText.length)
        }

    @Test
    fun disclosure_blocksUntilConfirmed_thenSendsTheDraft() =
        runTest {
            val rig = rig(SendTranslationTier.Forced, consentAccepted = false)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertTrue(rig.state.needsDisclosure)
            assertTrue("确认前不能向服务器发送任何文字", rig.translation.calls.isEmpty())
            assertTrue(rig.sentMessages().isEmpty())

            rig.viewModel.confirmSendTranslationDisclosure()
            runCurrent()
            assertFalse(rig.state.needsDisclosure)
            assertEquals(listOf("[es] 你好"), rig.sentMessages())
        }

    @Test
    fun disclosure_declinedSendsNothingAndKeepsDraft() =
        runTest {
            val rig = rig(SendTranslationTier.Forced, consentAccepted = false)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            rig.viewModel.dismissSendTranslationDisclosure()
            runCurrent()
            assertFalse(rig.state.needsDisclosure)
            assertTrue(rig.translation.calls.isEmpty())
            assertTrue(rig.sentMessages().isEmpty())
            assertEquals("你好", rig.composerText)
        }

    @Test
    fun endToEnd_forcedRefusesToSendWithReason_optionalHidesTheEntry() =
        runTest {
            val forced = rig(SendTranslationTier.Forced, e2ee = true)
            forced.type("你好")
            assertFalse(forced.viewModel.sendDraft())
            runCurrent()
            assertTrue(forced.sentMessages().isEmpty())
            assertTrue(forced.translation.calls.isEmpty())
            assertEquals(TranslationFailureKind.E2eeDisabled, forced.state.failure)

            val optional = rig(SendTranslationTier.Optional, e2ee = true)
            assertFalse(optional.state.visible)
            optional.type("你好")
            optional.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好"), optional.sentMessages())
        }

    @Test
    fun withoutTranslationChannel_sendsPlainText() =
        runTest {
            val rig = rig(SendTranslationTier.Forced, withRepository = false)
            assertFalse(rig.state.visible)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好"), rig.sentMessages())
        }

    @Test
    fun secondSendWhileTranslating_isRejected_andEditedDraftIsLeftAlone() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            val gate = CompletableDeferred<Unit>()
            rig.translation.gate = gate
            rig.type("你好")
            assertTrue(rig.viewModel.sendDraft())
            runCurrent()
            assertTrue(rig.state.busy)
            assertFalse("在途时不重复提交", rig.viewModel.sendDraft())

            // 等译文期间用户改了输入框：译文照发，输入框保持用户当前内容，不被清掉。
            rig.type("再见")
            gate.complete(Unit)
            runCurrent()
            assertEquals(listOf("[es] 你好"), rig.sentMessages())
            assertEquals("再见", rig.composerText)
            assertFalse(rig.state.busy)
        }


    // ---- original_text 契约：说明文字 / 编辑 / 译到输入框 / 收藏夹 / 转发附言 / 链接预览 ----

    private fun Rig.lastSent(): ChatMessage =
        kotlinx.coroutines.runBlocking { repository.messages(room).first() }.last { it.senderId == "user-me" }

    @Test
    fun attachmentCaption_translatedBeforeUpload_originalKept_fileNameUntouched() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.type("看这个文件")
            rig.viewModel.uploadAndSendAttachment(
                file = com.redcode.im.androidapp.core.model.AttachmentUploadPayload("x".encodeToByteArray(), "报告.pdf", "application/pdf"),
                type = com.redcode.im.androidapp.core.model.MessagePartType.File,
                snapshot = rig.viewModel.attachmentSendDraftSnapshot(),
            )
            runCurrent()
            val sent = rig.lastSent()
            assertEquals("[es] 看这个文件", sent.text)
            assertEquals("看这个文件", sent.originalText)
            assertEquals("报告.pdf", sent.parts.single { it.attachment != null }.attachment?.name)
            assertEquals(listOf("看这个文件"), rig.translation.calls.map { it.first })
        }

    @Test
    fun attachmentCaption_translationFailureSendsNothing_andNoCaptionNeedsNoTranslation() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Network)
            rig.type("看这个文件")
            val file = com.redcode.im.androidapp.core.model.AttachmentUploadPayload("x".encodeToByteArray(), "a.pdf", "application/pdf")
            val type = com.redcode.im.androidapp.core.model.MessagePartType.File
            rig.viewModel.uploadAndSendAttachment(file, type, rig.viewModel.attachmentSendDraftSnapshot())
            runCurrent()
            assertTrue("失败不发原文，也不发附件", rig.sentMessages().isEmpty())
            assertEquals(TranslationFailureKind.Network, rig.state.failure)
            // 恢复：清空说明文字后只发附件，不请求翻译。
            rig.type("")
            rig.viewModel.uploadAndSendAttachment(file, type, rig.viewModel.attachmentSendDraftSnapshot())
            runCurrent()
            assertEquals(1, rig.translation.calls.size)
            assertNull(rig.lastSent().originalText)
        }

    @Test
    fun editTranslatedMessage_retranslatesCurrentInput_noNestingOfOldOriginal() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            val first = rig.lastSent()
            rig.viewModel.startEditMessage(first)
            // 发送翻译生效：编辑框从发送人原文开始。
            assertEquals("你好", rig.viewModel.uiState.value.editDraft)
            rig.viewModel.onEditDraftChange("早上好")
            rig.viewModel.saveMessageEdit()
            runCurrent()
            val edited = rig.lastSent()
            assertEquals("[es] 早上好", edited.text)
            assertEquals("早上好", edited.originalText)
            assertNull(rig.viewModel.uiState.value.editingMessageId)
        }

    @Test
    fun editWithTranslationOff_sendsPlainAndClearsOriginal_failureKeepsEditOpen() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            val first = rig.lastSent()
            rig.viewModel.startEditMessage(first)
            rig.viewModel.onEditDraftChange("再见")
            rig.translation.results += TranslationFailure(TranslationFailureKind.Timeout)
            rig.viewModel.saveMessageEdit()
            runCurrent()
            assertEquals("失败不改消息", "[es] 你好", rig.lastSent().text)
            assertEquals("你好", rig.lastSent().originalText)
            assertEquals(TranslationFailureKind.Timeout, rig.state.failure)
            assertEquals(first.id, rig.viewModel.uiState.value.editingMessageId)
            // 恢复后重试成功。
            rig.viewModel.saveMessageEdit()
            runCurrent()
            assertEquals("[es] 再见", rig.lastSent().text)
            assertEquals("再见", rig.lastSent().originalText)
        }

    @Test
    fun translateToInput_fillsTranslation_thenSendKeepsStashedOriginal() =
        runTest {
            val rig = rig(SendTranslationTier.Optional)
            rig.type("你好，请发货")
            assertTrue(rig.viewModel.translateDraftToInput())
            runCurrent()
            assertEquals("[es] 你好，请发货", rig.composerText)
            assertTrue(rig.state.hasStashedOriginal)
            // 发送人小改译文后发送：content = 输入框内容，original_text = 暂存原文；不再二次翻译。
            rig.composerTextEdit("[es] 你好，请发货!")
            runCurrent()
            assertTrue(rig.state.hasStashedOriginal)
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(1, rig.translation.calls.size)
            assertEquals("[es] 你好，请发货!", rig.lastSent().text)
            assertEquals("你好，请发货", rig.lastSent().originalText)
            assertFalse(rig.state.hasStashedOriginal)
        }

    @Test
    fun translateToInput_clearedOrRewrittenInputDropsTheStash_andKeepOriginalOffDropsIt() =
        runTest {
            val rig = rig(SendTranslationTier.Optional)
            rig.type("你好，请发货")
            rig.viewModel.translateDraftToInput()
            runCurrent()
            rig.composerTextEdit("")
            runCurrent()
            assertFalse(rig.state.hasStashedOriginal)
            rig.type("Gracias por todo")
            rig.viewModel.sendDraft()
            runCurrent()
            assertNull(rig.lastSent().originalText)

            val off = rig(SendTranslationTier.Optional, settings = UserSettings(translateKeepOriginal = false))
            off.type("你好，请发货")
            off.viewModel.translateDraftToInput()
            runCurrent()
            off.viewModel.sendDraft()
            runCurrent()
            assertEquals("[es] 你好，请发货", off.lastSent().text)
            assertNull(off.lastSent().originalText)
        }

    @Test
    fun translateToInput_failureLeavesInputAndShowsReason() =
        runTest {
            val rig = rig(SendTranslationTier.Optional)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Upstream)
            rig.type("你好")
            rig.viewModel.translateDraftToInput()
            runCurrent()
            assertEquals("你好", rig.composerText)
            assertEquals(TranslationFailureKind.Upstream, rig.state.failure)
            assertFalse(rig.state.hasStashedOriginal)
        }

    @Test
    fun favoritesRoom_hasNoSendTranslation() =
        runTest {
            val favorites =
                com.redcode.im.androidapp.core.model.ChatSummary(
                    roomId = room, title = "收藏夹", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Favorite,
                    lastMessagePreview = "", updatedAt = Instant.EPOCH,
                )
            val rig =
                rig(SendTranslationTier.Forced, wrap = { inner ->
                    object : ChatRepository by inner {
                        override val chats: Flow<List<com.redcode.im.androidapp.core.model.ChatSummary>> = flowOf(listOf(favorites))
                    }
                })
            runCurrent()
            assertFalse(rig.state.visible)
            rig.type("你好")
            rig.viewModel.sendDraft()
            runCurrent()
            assertEquals(listOf("你好"), rig.sentMessages())
            assertTrue(rig.translation.calls.isEmpty())
        }

    @Test
    fun forwardNote_translatedByTargetRoomPeerLanguage_fallsBackToDefaultPair() =
        runTest {
            val withPeer =
                com.redcode.im.androidapp.core.model.ChatSummary(
                    roomId = "target-en", title = "t", roomType = com.redcode.im.androidapp.core.model.ChatRoomType.Direct,
                    lastMessagePreview = "", updatedAt = Instant.EPOCH, translatePeerLang = "en",
                )
            val rig =
                rig(SendTranslationTier.Forced, wrap = { inner ->
                    object : ChatRepository by inner {
                        override val chats: Flow<List<com.redcode.im.androidapp.core.model.ChatSummary>> = flowOf(listOf(withPeer))
                    }
                })
            runCurrent()
            rig.viewModel.sendPlainNote("target-en", "请看一下")
            rig.viewModel.sendPlainNote("target-unknown", "请看一下")
            assertEquals(
                listOf(TranslationLanguage.En, TranslationLanguage.Es),
                rig.translation.calls.map { it.third },
            )
            val sent = kotlinx.coroutines.runBlocking { rig.repository.messages("target-en").first() }.single()
            assertEquals("[en] 请看一下", sent.text)
            assertEquals("请看一下", sent.originalText)
        }

    @Test
    fun forwardNote_failureThrowsAndSendsNothing() =
        runTest {
            val rig = rig(SendTranslationTier.Forced)
            rig.translation.results += TranslationFailure(TranslationFailureKind.Network)
            val error = runCatching { rig.viewModel.sendPlainNote("target", "请看一下") }.exceptionOrNull()
            assertTrue(error is TranslationFailure)
            assertTrue(kotlinx.coroutines.runBlocking { rig.repository.messages("target").first() }.isEmpty())
        }

    @Test
    fun translatingWhileUserEdits_detachedSendKeepsLinkPreviewToken() =
        runTest {
            val captured = mutableListOf<Triple<String, String?, String?>>()
            val rig =
                rig(SendTranslationTier.Forced, wrap = { inner ->
                    object : ChatRepository by inner {
                        override suspend fun sendTextWithLinkPreview(
                            roomId: String, senderId: String, senderName: String, text: String, quotedMessageId: String?,
                            linkPreviewToken: String, draftPreview: com.redcode.im.androidapp.core.model.MessageLinkPreview?, originalText: String?,
                        ): ChatMessage {
                            captured += Triple(text, linkPreviewToken, originalText)
                            return inner.sendText(roomId, senderId, senderName, text, quotedMessageId, originalText)
                        }
                    }
                })
            val url = "https://example.com/a"
            rig.viewModel.setLinkPreviewForTest(url, "tok-1")
            rig.type("看这个 $url")
            val gate = CompletableDeferred<Unit>()
            rig.translation.gate = gate
            rig.viewModel.sendDraft()
            runCurrent()
            rig.type("别的")
            gate.complete(Unit)
            runCurrent()
            assertEquals(listOf(Triple("[es] 看这个 $url", "tok-1", "看这个 $url")), captured)
        }

    // ---- 接收自动翻译（ViewModel 集成）----

    private val incoming =
        ChatMessage(
            id = "m1",
            roomId = room,
            senderId = "user-other",
            senderName = "Other",
            text = "see you tomorrow",
            status = MessageStatus.Sent,
            createdAt = Instant.parse("2026-12-09T00:00:00Z"),
        )

    private fun TestScope.autoRig(
        entitlements: Entitlements = Entitlements(receiveAutoTranslateDefault = true),
        settings: UserSettings? = UserSettings(translateReceiveAuto = true),
        consentAccepted: Boolean = true,
        results: List<Any> = emptyList(),
    ): Pair<ChatDetailViewModel, ScriptedTranslation> {
        AccountEntitlements.update(entitlements)
        val translation = ScriptedTranslation().also { it.results.addAll(results) }
        val consent = InMemoryUserPreferenceStore()
        if (consentAccepted) kotlinx.coroutines.runBlocking { consent.setTranslationDisclosureAccepted(true) }
        val chat: ChatRepository =
            object : ChatRepository by InMemoryChatRepository() {
                override fun messages(roomId: String): Flow<List<ChatMessage>> = MutableStateFlow(listOf(incoming))
            }
        val viewModel =
            ChatDetailViewModel(
                chatRepository = chat,
                roomId = room,
                currentUserId = "user-me",
                currentUserName = "Me",
                translationRepository = translation,
                translationConsentStore = consent,
                userSettings = flowOf(settings),
            )
        backgroundScope.launch(UnconfinedTestDispatcher(testScheduler)) { viewModel.uiState.collect {} }
        runCurrent()
        return viewModel to translation
    }

    @Test
    fun autoTranslate_translatesIncomingTextIntoTheUiState() =
        runTest {
            val (viewModel, translation) = autoRig()
            val item = viewModel.uiState.value.translation.items["m1"]
            assertEquals(TranslationPhase.Success, item?.phase)
            // 单测里界面语言按简体中文解析：目标语言跟随界面 = 中文，原文按文字识别 = 英语。
            assertEquals(listOf(Triple("see you tomorrow", TranslationLanguage.En, TranslationLanguage.Zh)), translation.calls)
            assertEquals("[zh] see you tomorrow", item?.text)
        }

    @Test
    fun autoTranslate_offWithoutEntitlementSettingOrConsent() =
        runTest {
            val noEntitlement = autoRig(entitlements = Entitlements.None)
            assertTrue(noEntitlement.second.calls.isEmpty())
            val settingOff = autoRig(settings = UserSettings(translateReceiveAuto = false))
            assertTrue(settingOff.second.calls.isEmpty())
            val noSettings = autoRig(settings = null)
            assertTrue(noSettings.second.calls.isEmpty())
            val noConsent = autoRig(consentAccepted = false)
            assertTrue("首次使用说明确认前不能把对方消息发去翻译", noConsent.second.calls.isEmpty())
            assertTrue(noConsent.first.uiState.value.translation.items.isEmpty())
        }

    @Test
    fun autoTranslate_failureIsSilentAndNotRetried() =
        runTest {
            val (viewModel, translation) = autoRig(results = listOf(TranslationFailure(TranslationFailureKind.Upstream)))
            assertEquals(1, translation.calls.size)
            assertTrue("自动翻译失败不在气泡里留错误", viewModel.uiState.value.translation.items.isEmpty())
            // 用户仍可手动翻译（走原有入口，失败 / 成功都有明确反馈）。
            viewModel.translateMessage(incoming, TranslationLanguage.En, TranslationLanguage.Zh)
            runCurrent()
            assertEquals(TranslationPhase.Success, viewModel.uiState.value.translation.items["m1"]?.phase)
            assertEquals(2, translation.calls.size)
        }
}
