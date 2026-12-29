package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.ChatMessageQuote
import com.redcode.im.androidapp.core.model.MessageAttachment
import com.redcode.im.androidapp.core.model.MessagePart
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.SendTranslationTier
import com.redcode.im.androidapp.data.translation.TranslationContextMessage
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.isOnlyProtectedSpans
import com.redcode.im.androidapp.data.usersettings.UserSettings
import java.time.Instant
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** D37：发送前翻译的组合 / 档位 / 判定规则，以及接收自动翻译的开关与候选选择（与 iOS、桌面口径一致）。 */
class ChatTranslationPolicyTest {
    // ---- SendTranslationComposer（与 iOS SendTranslationComposer、桌面 test_bridge_send_translation 同一组用例）----

    @Test
    fun composer_keepOriginalPutsTranslationFirstThenBlankLineThenOriginal() {
        assertEquals(ComposedSend("Hola", "你好"), SendTranslationComposer.compose(" 你好 ", "Hola", keepOriginal = true))
    }

    @Test
    fun composer_withoutKeepOriginalSendsTranslationOnly() {
        assertEquals(ComposedSend("Hola", null), SendTranslationComposer.compose("你好", " Hola ", keepOriginal = false))
    }

    @Test
    fun composer_emptyOrIdenticalTranslationSendsOriginal() {
        assertEquals(ComposedSend("Hola", null), SendTranslationComposer.compose("Hola", "Hola", keepOriginal = true))
        assertEquals(ComposedSend("你好", null), SendTranslationComposer.compose("你好", "  ", keepOriginal = true))
        assertEquals(ComposedSend("你好", null), SendTranslationComposer.compose("你好", null, keepOriginal = true))
    }

    // ---- 发送前翻译：语言对、档位、判定 ----

    @Test
    fun pair_usesEntitlementDefaultPairAndFallsBackToZhEs() {
        assertEquals(TranslationLanguage.Zh to TranslationLanguage.Es, SendTranslationPolicy.pair(Entitlements.None))
        assertEquals(
            TranslationLanguage.Es to TranslationLanguage.En,
            SendTranslationPolicy.pair(Entitlements(sendTranslationDefaultPair = "es" to "en")),
        )
        // 不认识的语言码 / 相同语言：回落默认。
        assertEquals(TranslationLanguage.Zh to TranslationLanguage.Es, SendTranslationPolicy.pair(Entitlements(sendTranslationDefaultPair = "fr" to "en")))
        assertEquals(TranslationLanguage.Zh to TranslationLanguage.Es, SendTranslationPolicy.pair(Entitlements(sendTranslationDefaultPair = "en" to "en")))
    }

    @Test
    fun effectiveTier_followsEntitlementAndHidesOptionalUnderEndToEnd() {
        fun tier(value: SendTranslationTier, repo: Boolean = true, e2ee: Boolean = false) =
            SendTranslationPolicy.effectiveTier(Entitlements(sendTranslation = value), repo, e2ee)
        assertEquals(SendTranslationTier.Off, tier(SendTranslationTier.Off))
        assertEquals(SendTranslationTier.Optional, tier(SendTranslationTier.Optional))
        assertEquals(SendTranslationTier.Forced, tier(SendTranslationTier.Forced))
        assertEquals(SendTranslationTier.Off, tier(SendTranslationTier.Forced, repo = false))
        assertEquals(SendTranslationTier.Off, tier(SendTranslationTier.Optional, e2ee = true))
        // 锁定档在 E2EE 下保持锁定（发送时给出原因，不发原文）。
        assertEquals(SendTranslationTier.Forced, tier(SendTranslationTier.Forced, e2ee = true))
    }

    @Test
    fun uiState_activeOnlyWhenForcedOrOptionalSwitchedOn() {
        assertFalse(SendTranslationUiState().active)
        assertFalse(SendTranslationUiState(tier = SendTranslationTier.Optional).active)
        assertTrue(SendTranslationUiState(tier = SendTranslationTier.Optional, optionalOn = true).active)
        assertTrue(SendTranslationUiState(tier = SendTranslationTier.Forced).active)
        assertTrue(SendTranslationUiState(tier = SendTranslationTier.Forced).locked)
        assertFalse(SendTranslationUiState().visible)
    }

    @Test
    fun decide_translatesOnlyWhenThereIsTextInAnotherLanguage() {
        val es = TranslationLanguage.Es
        assertEquals(SendTranslationPolicy.Decision.Translate(TranslationLanguage.Zh, es), SendTranslationPolicy.decide("你好，明天见", es))
        assertEquals(SendTranslationPolicy.Decision.Translate(TranslationLanguage.En, es), SendTranslationPolicy.decide("see you tomorrow", es))
        // 已经是目标语言、只有表情 / 数字 / 链接：不翻译，原文发送。
        assertEquals(SendTranslationPolicy.Decision.SendOriginal, SendTranslationPolicy.decide("Hola, ¿cómo estás?", es))
        assertEquals(SendTranslationPolicy.Decision.SendOriginal, SendTranslationPolicy.decide("👍 123", es))
        assertEquals(SendTranslationPolicy.Decision.SendOriginal, SendTranslationPolicy.decide("https://example.com/a", es))
        // 超过服务端单条上限。
        assertEquals(SendTranslationPolicy.Decision.TooLong, SendTranslationPolicy.decide("你".repeat(5001), es))
        assertEquals(SendTranslationPolicy.Decision.Translate(TranslationLanguage.Zh, es), SendTranslationPolicy.decide("你".repeat(5000), es))
    }

    // ---- 接收自动翻译 ----

    private val optedIn = Entitlements(receiveAutoTranslateDefault = true)

    @Test
    fun receiveEnabled_roomModeWinsThenAccountSetting_andNeedsEntitlement() {
        val on = UserSettings(translateReceiveAuto = true)
        val off = UserSettings(translateReceiveAuto = false)
        // 会话设置优先：1 开、2 关、0 跟随账号。
        assertTrue(ReceiveAutoTranslatePolicy.enabled(1, off, optedIn))
        assertFalse(ReceiveAutoTranslatePolicy.enabled(2, on, optedIn))
        assertTrue(ReceiveAutoTranslatePolicy.enabled(0, on, optedIn))
        assertFalse(ReceiveAutoTranslatePolicy.enabled(0, off, optedIn))
        // 账号设置没读到：不翻译（fail closed）。
        assertFalse(ReceiveAutoTranslatePolicy.enabled(0, null, optedIn))
        assertTrue(ReceiveAutoTranslatePolicy.enabled(1, null, optedIn))
        // 没有任何翻译权益：设置入口不可见，服务端默认值也不能让对方消息被送去翻译。
        assertFalse(ReceiveAutoTranslatePolicy.enabled(0, on, Entitlements.None))
        assertFalse(ReceiveAutoTranslatePolicy.enabled(1, on, Entitlements.None))
        // 发送翻译、中文翻译任一权益都算开通。
        assertTrue(ReceiveAutoTranslatePolicy.enabled(0, on, Entitlements(sendTranslation = SendTranslationTier.Optional)))
        assertTrue(ReceiveAutoTranslatePolicy.enabled(0, on, Entitlements(translationZh = true)))
    }

    @Test
    fun receiveTarget_settingThenUiLanguage() {
        assertEquals(TranslationLanguage.Es, ReceiveAutoTranslatePolicy.targetLanguage(UserSettings(translateTargetLang = "es"), "zh-CN"))
        assertEquals(TranslationLanguage.Zh, ReceiveAutoTranslatePolicy.targetLanguage(null, "zh-CN"))
        assertEquals(TranslationLanguage.Zh, ReceiveAutoTranslatePolicy.targetLanguage(UserSettings(), "zh-TW"))
        assertEquals(TranslationLanguage.Es, ReceiveAutoTranslatePolicy.targetLanguage(UserSettings(), "es"))
        assertEquals(TranslationLanguage.En, ReceiveAutoTranslatePolicy.targetLanguage(UserSettings(), "en"))
        assertEquals(TranslationLanguage.En, ReceiveAutoTranslatePolicy.targetLanguage(UserSettings(), "ru"))
    }

    private fun incoming(id: String, text: String, sender: String = "other", status: MessageStatus = MessageStatus.Sent, parts: List<MessagePart> = emptyList()) =
        ChatMessage(
            id = id,
            roomId = "room",
            senderId = sender,
            senderName = sender,
            text = text,
            status = status,
            createdAt = Instant.parse("2026-12-09T00:00:00Z"),
            parts = parts,
        )

    private fun candidates(
        messages: List<ChatMessage>,
        settings: UserSettings? = UserSettings(translateReceiveAuto = true),
        roomMode: Int = 0,
        peerLang: String? = null,
        ui: String = "zh-CN",
    ) = ReceiveAutoTranslatePolicy.candidates(messages, "me", settings, roomMode, peerLang, optedIn, ui) { true }

    private fun imagePart() =
        MessagePart(position = 1, type = MessagePartType.Image, attachment = MessageAttachment(key = "f/x.png", name = "x.png", mime = "image/png", size = 1))

    @Test
    fun candidates_onlyOthersTextAndCaptionedAttachmentsAndSkipSameLanguageAndSkipList() {
        val messages =
            listOf(
                incoming("a", "see you tomorrow"),
                incoming("b", "你好"), // 已是目标语言（界面中文）
                incoming("c", "mine, translated before send", sender = "me").copy(originalText = "我的，发送前已译"),
                incoming("d", "sending...", status = MessageStatus.Pending),
                // 带说明文字的图片：翻译的是说明文字（服务端在 content 里追加的 [图片] 占位不送去翻译）。
                incoming("e", "photo caption [图片]", parts = listOf(imagePart())),
                // 纯附件：content 只有占位摘要，没有可翻译的说明文字。
                incoming("f", "[图片]", parts = listOf(imagePart())),
                incoming("g", "[文件]", parts = listOf(imagePart().copy(type = MessagePartType.File))),
            )
        val result = candidates(messages)
        assertEquals(listOf("e", "a"), result.map { it.message.id })
        assertTrue(result.all { it.source == TranslationLanguage.En && it.target == TranslationLanguage.Zh })

        // “不翻译的语言”命中原文语言：跳过。
        assertTrue(candidates(messages, UserSettings(translateReceiveAuto = true, translateSkipLangs = listOf("en"))).isEmpty())
    }

    @Test
    fun translatableText_takesCaptionOnlyNeverThePlaceholderSummary() {
        // 文字消息：就是正文。
        assertEquals("hello", incoming("t", "hello").translatableText())
        // 图文：说明文字（保留换行），占位摘要去掉。
        assertEquals("line one\nline two", incoming("i", "line one\nline two [图片]", parts = listOf(imagePart())).translatableText())
        // 说明文字在 text 部件里，content 只有占位：取部件文字。
        val withTextPart = incoming("p", "[图片]", parts = listOf(MessagePart(position = 0, type = MessagePartType.Text, text = "from the part"), imagePart()))
        assertEquals("from the part", withTextPart.translatableText())
        // 纯附件 / 附件部件缺失但类型明确是媒体：不把占位（或其本地化文案）当正文。
        assertEquals("", incoming("v", "[视频]", parts = listOf(imagePart().copy(type = MessagePartType.Video))).translatableText())
        assertEquals("", incoming("n", "[图片]").copy(messageType = "image").translatableText())
        assertEquals("看这个", incoming("n2", "看这个 [图片]").copy(messageType = "mixed").translatableText())
        assertFalse(ReceiveAutoTranslatePolicy.isIncomingText(incoming("n", "[图片]").copy(messageType = "image"), "me"))
        assertTrue(ReceiveAutoTranslatePolicy.isIncomingText(incoming("c", "caption [图片]", parts = listOf(imagePart())), "me"))
    }

    @Test
    fun autoTranslate_includesOwnForeignTextWithoutOriginalButSkipsChineseAndPreTranslated() {
        val esSelf = incoming("s-es", "Hoy te llevaré a conocer la plataforma", sender = "me")
        val zhSelf = incoming("s-zh", "早上好，今天聊什么", sender = "me")
        val preTranslatedSelf = incoming("s-orig", "Buenos días, Fabian", sender = "me").copy(originalText = "早上好，Fabian")
        val list = listOf(esSelf, zhSelf, preTranslatedSelf)
        val result =
            ReceiveAutoTranslatePolicy.candidates(
                messages = list,
                selfUserId = "me",
                settings = UserSettings(translateReceiveAuto = true),
                roomMode = 1,
                peerLang = "es",
                entitlements = optedIn,
                uiLanguageTag = "zh-Hans",
                canOffer = { true },
            )
        // 仅己方直发西语且无 originalText 会被自动翻译；peerLang="es" 不得影响己方中文消息的语言识别。
        assertEquals(listOf("s-es"), result.map { it.message.id })
        assertEquals(TranslationLanguage.Es, result.first().source)
        assertEquals(TranslationLanguage.Zh, result.first().target)
    }

    @Test
    fun effectiveTier_favoritesRoomHasNoSendTranslation() {
        val forced = Entitlements(sendTranslation = SendTranslationTier.Forced)
        assertEquals(SendTranslationTier.Forced, SendTranslationPolicy.effectiveTier(forced, hasRepository = true, endToEnd = false))
        assertEquals(SendTranslationTier.Off, SendTranslationPolicy.effectiveTier(forced, hasRepository = true, endToEnd = false, favoriteRoom = true))
    }

    // ---- “译到输入框”暂存原文何时作废 ----

    @Test
    fun translateToInput_smallEditsKeepTheStash_clearingOrRewritingDropsIt() {
        val filled = "Hola, ¿puedes enviarme el pedido hoy por la tarde?"
        assertTrue(TranslateToInputPolicy.stillApplies(filled, filled))
        assertTrue("补标点", TranslateToInputPolicy.stillApplies(filled, filled + " Gracias."))
        assertTrue("改一个词", TranslateToInputPolicy.stillApplies(filled, filled.replace("hoy", "mañana")))
        assertTrue("首尾空白", TranslateToInputPolicy.stillApplies(filled, "  $filled \n"))
        assertFalse("清空", TranslateToInputPolicy.stillApplies(filled, ""))
        assertFalse("只剩空白", TranslateToInputPolicy.stillApplies(filled, "   "))
        assertFalse("整句重写", TranslateToInputPolicy.stillApplies(filled, "你好，请问今天下午能把货发给我吗？"))
        assertFalse("几乎删光", TranslateToInputPolicy.stillApplies(filled, "Hola"))
        assertFalse("追加一大段新内容", TranslateToInputPolicy.stillApplies(filled, filled + " " + "otra frase completamente nueva ".repeat(6)))
    }

    // ---- @提及 / 链接：受保护片段在发送翻译路径里的行为（与服务端 translation_protect.rs 同一组样例）----

    @Test
    fun protectedSpans_onlyMentionsUrlsEmailsAreNotTranslated_butMixedTextIs() {
        assertTrue(isOnlyProtectedSpans("@小王"))
        assertTrue(isOnlyProtectedSpans("https://example.com 👍"))
        assertTrue(isOnlyProtectedSpans("@a @b 123"))
        assertTrue(isOnlyProtectedSpans("www.example.org/path?a=1"))
        assertTrue(isOnlyProtectedSpans("team@example.com"))
        assertFalse(isOnlyProtectedSpans("@小王 你好"))
        assertFalse(isOnlyProtectedSpans("看这个 https://example.com/a?b=1&c=2 然后回复"))
        // 链接后紧跟的中文不被吞进链接，也不被当成“受保护”。
        assertFalse(isOnlyProtectedSpans("https://example.com/x。然后开会"))
        // 提及后的中文标点不属于提及。
        assertFalse(isOnlyProtectedSpans("@小王，你好"))
        assertTrue(isOnlyProtectedSpans("@小王，"))
    }

    @Test
    fun decide_textThatIsOnlyMentionOrLinkIsSentAsIs_andMixedTextIsTranslatedWhole() {
        assertEquals(SendTranslationPolicy.Decision.SendOriginal, SendTranslationPolicy.decide("@小王", TranslationLanguage.Es))
        assertEquals(SendTranslationPolicy.Decision.SendOriginal, SendTranslationPolicy.decide("https://example.com/a?b=1", TranslationLanguage.Es))
        assertEquals(
            SendTranslationPolicy.Decision.Translate(TranslationLanguage.Zh, TranslationLanguage.Es),
            SendTranslationPolicy.decide("@小王 看这个 https://example.com/a?b=1&c=2", TranslationLanguage.Es),
        )
    }

    @Test
    fun candidates_roomOffOrAccountOffYieldsNothing_andPeerLangOverridesGuess() {
        val messages = listOf(incoming("a", "ok"))
        assertTrue(candidates(messages, roomMode = 2).isEmpty())
        assertTrue(candidates(messages, UserSettings(translateReceiveAuto = false)).isEmpty())
        // 对方语言已知（会话设置）：直接用它作为原文语言；与目标相同则不翻译。
        assertEquals(TranslationLanguage.Es, candidates(messages, peerLang = "es-MX").single().source)
        assertTrue(candidates(messages, peerLang = "zh").isEmpty())
    }

    @Test
    fun candidates_onlyConsidersTheMostRecentSixEligibleMessages() {
        val messages = (1..9).map { incoming("m$it", "message number $it from friend") }
        val result = candidates(messages)
        assertEquals((4..9).map { "m$it" }.reversed(), result.map { it.message.id })
        assertNull(result.firstOrNull { it.message.id == "m3" })
    }

    @Test
    fun contextBuilder_collectsUpToThreePrecedingAndReplyWithoutDuplicationOrDeleted() {
        val q = incoming("q1", "Hoy empieza la dinámica")
        val messages = listOf(
            incoming("old", "demasiado viejo"),
            q,
            ChatMessage(
                id = "sys",
                roomId = "r1",
                senderId = "sys",
                senderName = "sys",
                text = "alguien entró",
                status = MessageStatus.Sent,
                createdAt = Instant.EPOCH,
                messageType = "system",
            ),
            ChatMessage(
                id = "del",
                roomId = "r1",
                senderId = "peer",
                senderName = "Peer",
                text = "borrado",
                status = MessageStatus.Sent,
                createdAt = Instant.EPOCH,
                isDeleted = true,
            ),
            ChatMessage(
                id = "me1",
                roomId = "r1",
                senderId = "me",
                senderName = "Me",
                text = "voy a mirar",
                status = MessageStatus.Sent,
                createdAt = Instant.EPOCH,
            ),
            incoming("p2", " ".repeat(5) + "a".repeat(260)),
            ChatMessage(
                id = "target",
                roomId = "r1",
                senderId = "peer",
                senderName = "Peer",
                text = "está muy buena chicos",
                status = MessageStatus.Sent,
                createdAt = Instant.EPOCH,
                quotedMessage = ChatMessageQuote(
                    id = "q1",
                    roomId = "r1",
                    senderId = "peer",
                    senderName = "Peer",
                    text = "Hoy empieza la dinámica",
                ),
            ),
        )
        val built = TranslationContextBuilder.build(messages, messages.last(), selfUserId = "me")
        assertEquals(
            listOf(
                TranslationContextMessage("peer", "demasiado viejo"),
                TranslationContextMessage("self", "voy a mirar"),
                TranslationContextMessage("peer", "a".repeat(240)),
                TranslationContextMessage("reply", "Hoy empieza la dinámica"),
            ),
            built,
        )
    }
}
