package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.MessagePartType
import com.redcode.im.androidapp.core.model.isSystemNotice
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.core.model.MessageStatus
import com.redcode.im.androidapp.core.model.visibleText
import com.redcode.im.androidapp.data.entitlements.Entitlements
import com.redcode.im.androidapp.data.entitlements.SendTranslationTier
import com.redcode.im.androidapp.data.translation.MAX_TRANSLATION_CHARS
import com.redcode.im.androidapp.data.translation.TranslationContextMessage
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.guessTranslationLanguage
import com.redcode.im.androidapp.data.translation.hasTranslatableText
import com.redcode.im.androidapp.data.translation.isOnlyProtectedSpans
import com.redcode.im.androidapp.data.usersettings.TranslateLanguages
import com.redcode.im.androidapp.data.usersettings.UserSettings

/** 发送前翻译定稿后的一条待发文字：[content] 是对方看到的正文，[originalText] 是只发给服务端留给发送人看的原文。 */
data class ComposedSend(val content: String, val originalText: String?)

/**
 * 发送前翻译的正文组合（与 iOS `SendTranslationComposer`、桌面 `bridge_send_tr_compose` 同一契约）：
 * 对方只收到译文（`content`）；[keepOriginal]（账号设置“发出翻译时保留原文”）为 true 时原文放进 `original_text`，
 * 服务端只回给发送人本人，由发送人自己的气泡在译文下方显示。不再把“译文\n\n原文”拼成一条正文。
 * 译文为空或与原文相同（无需翻译）时只发原文、不带 `original_text`。
 */
object SendTranslationComposer {
    fun compose(original: String, translated: String?, keepOriginal: Boolean): ComposedSend {
        val source = original.trim()
        val target = translated?.trim().orEmpty()
        if (target.isEmpty() || target == source) return ComposedSend(source, null)
        return ComposedSend(target, if (keepOriginal) source else null)
    }
}

/**
 * “译到输入框再编辑发送”：译文填回输入框后暂存的原文。输入框被清空或改动过大（与填入的译文相比保留不到一半）
 * 就不再算同一条消息，丢弃暂存；小改（改几个词、补标点）保留，发送时 `original_text` 仍是暂存原文。
 */
internal data class TranslateToInputStash(val original: String, val filled: String)

internal object TranslateToInputPolicy {
    /** [current]（输入框当前文字）是否仍可视为在 [filled]（填入的译文）上的小改。 */
    fun stillApplies(filled: String, current: String): Boolean {
        val a = filled.trim()
        val b = current.trim()
        if (b.isEmpty() || a.isEmpty()) return false
        if (a == b) return true
        // 公共前缀 + 公共后缀（互不重叠）占译文长度的比例：中间插入 / 删除 / 替换几个词仍然很高。
        val limit = minOf(a.length, b.length)
        var prefix = 0
        while (prefix < limit && a[prefix] == b[prefix]) prefix++
        var suffix = 0
        while (suffix < limit - prefix && a[a.length - 1 - suffix] == b[b.length - 1 - suffix]) suffix++
        return (prefix + suffix) * 2 >= a.length && (prefix + suffix) * 2 >= b.length
    }
}

/** 发送前翻译在聊天页输入栏的状态（`msg.send_translation` 权益）。 */
data class SendTranslationUiState(
    /** 生效档位：OFF 没有入口；OPTIONAL 输入栏有开关；FORCED 锁定为开。 */
    val tier: SendTranslationTier = SendTranslationTier.Off,
    /** 默认语言对（`msg.send_translation.default_pair`，缺省 zh → es）；原文语言发送时再按文字识别。 */
    val source: TranslationLanguage = TranslationLanguage.Zh,
    val target: TranslationLanguage = TranslationLanguage.Es,
    /** OPTIONAL 档的开关（本次运行内有效）。 */
    val optionalOn: Boolean = false,
    /** 正在翻译（发送在等译文）。 */
    val busy: Boolean = false,
    /** 最近一次发送前翻译失败的原因；正文保留在输入框，不发原文。 */
    val failure: TranslationFailureKind? = null,
    /** 首次使用前需要用户确认说明（确认前不向服务器发送任何文字）。 */
    val needsDisclosure: Boolean = false,
    /** 输入框里的译文是“译到输入框”填进去的（发送时会带上暂存原文）：条上提示用，不影响发送规则。 */
    val hasStashedOriginal: Boolean = false,
) {
    val visible: Boolean get() = tier != SendTranslationTier.Off
    val locked: Boolean get() = tier == SendTranslationTier.Forced

    /** 发送时是否先翻译。 */
    val active: Boolean get() = tier == SendTranslationTier.Forced || (tier == SendTranslationTier.Optional && optionalOn)
}

internal object SendTranslationPolicy {
    val DEFAULT_PAIR: Pair<TranslationLanguage, TranslationLanguage> = TranslationLanguage.Zh to TranslationLanguage.Es

    fun pair(entitlements: Entitlements): Pair<TranslationLanguage, TranslationLanguage> {
        val pair = entitlements.sendTranslationDefaultPair ?: return DEFAULT_PAIR
        val source = TranslationLanguage.fromCode(pair.first)
        val target = TranslationLanguage.fromCode(pair.second)
        return if (source != null && target != null && source != target) source to target else DEFAULT_PAIR
    }

    /**
     * 生效档位：没有翻译通道时关闭；全局 E2EE 下服务端拒绝云翻译——可选档不提供入口，
     * 锁定档保持锁定（发送时给出原因，不发原文）。
     */
    fun effectiveTier(
        entitlements: Entitlements,
        hasRepository: Boolean,
        endToEnd: Boolean,
        favoriteRoom: Boolean = false,
    ): SendTranslationTier =
        when {
            // 收藏夹（自己的会话）没有“对方”，发送前翻译不生效（接收自动翻译同样排除自己的消息）。
            !hasRepository || favoriteRoom -> SendTranslationTier.Off
            endToEnd && entitlements.sendTranslation == SendTranslationTier.Optional -> SendTranslationTier.Off
            else -> entitlements.sendTranslation
        }

    sealed interface Decision {
        /** 不翻译，按原文发送（文字没有可翻译内容，或本身已是目标语言）。 */
        data object SendOriginal : Decision

        /** 文字超过服务端单条上限，不发送。 */
        data object TooLong : Decision

        data class Translate(val source: TranslationLanguage, val target: TranslationLanguage) : Decision
    }

    fun decide(original: String, target: TranslationLanguage): Decision {
        val text = original.trim()
        if (text.length > MAX_TRANSLATION_CHARS) return Decision.TooLong
        if (!hasTranslatableText(text) || isOnlyProtectedSpans(text)) return Decision.SendOriginal
        val source = guessTranslationLanguage(text)
        return if (source == target) Decision.SendOriginal else Decision.Translate(source, target)
    }
}

/** 接收自动翻译要翻译的一条消息及语言对。 */
data class AutoTranslateCandidate(
    val message: ChatMessage,
    val source: TranslationLanguage,
    val target: TranslationLanguage,
    val context: List<TranslationContextMessage> = emptyList(),
)

/**
 * 为待翻译消息组装只读对话上下文（不含任何发送者姓名、ID、房间号或消息 ID）：
 * - 按时间顺序取目标消息之前最多 3 条符合条件的可见消息（跳过已删除、系统提示、投票、未知类型、空白与重复的引用源）；
 * - 若目标消息引用了未删除的消息，在末尾追加一条 `reply`；
 * - 每条裁剪到 240 个 Unicode 字符，最多 4 条，避免泄露隐私或拖慢上游。
 */
internal object TranslationContextBuilder {
    const val MAX_PRECEDING = 3
    const val MAX_ITEM_CHARS = 240

    fun build(
        messages: List<ChatMessage>,
        target: ChatMessage,
        selfUserId: String,
    ): List<TranslationContextMessage> {
        val index = messages.indexOfFirst { it.id == target.id }
        val quote = target.quotedMessage
        val preceding = mutableListOf<TranslationContextMessage>()
        if (index > 0) {
            for (i in index - 1 downTo 0) {
                if (preceding.size >= MAX_PRECEDING) break
                val message = messages[i]
                if (!isEligible(message)) continue
                if (quote != null && message.id == quote.id) continue
                val text = cap(message.translatableText()) ?: continue
                preceding += TranslationContextMessage(
                    role = if (message.senderId == selfUserId) "self" else "peer",
                    text = text,
                )
            }
            preceding.reverse()
        }
        if (quote != null && !quote.isDeleted) {
            val quotedInWindow = messages.firstOrNull { it.id == quote.id }
            val safe = quotedInWindow == null || (!quotedInWindow.isDeleted && quotedInWindow.deletedReason == null && !quotedInWindow.isUnsupported)
            if (safe) {
                cap(quote.text)?.let { preceding += TranslationContextMessage(role = "reply", text = it) }
            }
        }
        return preceding
    }

    private fun isEligible(message: ChatMessage): Boolean =
        !message.isDeleted &&
            message.deletedReason == null &&
            !message.isUnsupported &&
            !message.isSystemNotice &&
            message.pollId == null &&
            message.status == MessageStatus.Sent

    private fun cap(raw: String): String? {
        val trimmed = raw.trim()
        if (trimmed.isEmpty()) return null
        val count = trimmed.codePointCount(0, trimmed.length)
        if (count <= MAX_ITEM_CHARS) return trimmed
        val end = trimmed.offsetByCodePoints(0, MAX_ITEM_CHARS)
        return trimmed.substring(0, end).trim().takeIf { it.isNotEmpty() }
    }
}

/**
 * 接收自动翻译（019 FR-030，与 iOS `AutoTranslationSettingsController.receivesAutoTranslation / skips` 一致）：
 * 会话设置（0 跟随账号、1 开、2 关）优先，否则跟随账号设置 `translate_receive_auto`；
 * 账号设置里“不翻译的语言”命中原文语言时跳过。
 *
 * 该能力按权益显示（`Entitlements.showsAutoTranslateSettings`）：没有权益时用户看不到设置入口，
 * 服务端默认值不应在用户不知情的情况下把对方消息发去翻译，所以按未开通处理。
 */
internal object ReceiveAutoTranslatePolicy {
    /** 只处理最近这么多条符合条件的他人文字消息（与桌面一致）。 */
    const val RECENT = 6

    fun enabled(roomMode: Int, settings: UserSettings?, entitlements: Entitlements): Boolean {
        if (!entitlements.showsAutoTranslateSettings) return false
        return when (roomMode) {
            1 -> true
            2 -> false
            else -> settings?.translateReceiveAuto == true
        }
    }

    /** 目标语言：账号设置的“翻译为”，缺省跟随界面语言（zh / en / es，其余按 en；与桌面一致）。 */
    fun targetLanguage(settings: UserSettings?, uiLanguageTag: String): TranslationLanguage {
        settings?.translateTargetLang?.let(TranslationLanguage::fromCode)?.let { return it }
        val tag = uiLanguageTag.lowercase()
        return when {
            tag.startsWith("zh") -> TranslationLanguage.Zh
            tag.startsWith("es") -> TranslationLanguage.Es
            else -> TranslationLanguage.En
        }
    }

    /**
     * 是不是该自动翻译的“他人文字消息”（非系统提示、已送达）。带说明文字的附件消息也算：翻译的是说明文字，
     * 没有说明文字的纯附件（图片、语音、文件）不算（服务端写进 content 的 `[图片]` 之类占位摘要不是正文）。
     */
    fun isIncomingText(message: ChatMessage, selfUserId: String): Boolean =
        message.senderId != selfUserId &&
            !message.isSystemNotice &&
            message.status == MessageStatus.Sent &&
            captionText(message).isNotBlank()

    /**
     * 是不是该自动翻译的文字消息（他人消息，或己方直发外语且无发送前翻译 `originalText` 的消息）。
     * 带说明文字的附件消息也算，没有说明文字的纯附件不算。
     */
    fun isAutoTranslatableText(message: ChatMessage, selfUserId: String): Boolean {
        if (message.senderId == selfUserId && !message.originalText.isNullOrBlank()) return false
        return !message.isSystemNotice &&
            message.status == MessageStatus.Sent &&
            captionText(message).isNotBlank()
    }

    /** 要翻译的正文（见 [translatableText]）。 */
    fun captionText(message: ChatMessage): String = message.translatableText()

    fun candidates(
        messages: List<ChatMessage>,
        selfUserId: String,
        settings: UserSettings?,
        roomMode: Int,
        peerLang: String?,
        entitlements: Entitlements,
        uiLanguageTag: String,
        canOffer: (ChatMessage) -> Boolean,
    ): List<AutoTranslateCandidate> {
        if (!enabled(roomMode, settings, entitlements)) return emptyList()
        val target = targetLanguage(settings, uiLanguageTag)
        val skip = settings?.translateSkipLangs.orEmpty().map { it.lowercase() }.toSet()
        val knownPeer = peerLang?.let(TranslateLanguages::normalize)?.let(TranslationLanguage::fromCode)
        val result = mutableListOf<AutoTranslateCandidate>()
        var seen = 0
        for (message in messages.asReversed()) {
            if (seen >= RECENT) break
            if (!isAutoTranslatableText(message, selfUserId) || !canOffer(message)) continue
            seen++
            // 关键：仅对方消息才能套用会话设置的 peerLang；己方直发消息一律按正文识别语言，避免中文被误判为西语送翻。
            val source =
                if (message.senderId != selfUserId) {
                    knownPeer ?: guessTranslationLanguage(message.translatableText())
                } else {
                    guessTranslationLanguage(message.translatableText())
                }
            if (source.code in skip || source == target) continue
            val context = TranslationContextBuilder.build(messages, message, selfUserId)
            result += AutoTranslateCandidate(message, source, target, context)
        }
        return result
    }
}

private val attachmentPlaceholder = Regex("\\[(?:图片|视频|语音|文件|消息|Sticker)]")
private val mediaMessageTypes = setOf("image", "video", "audio", "file", "mixed")

/**
 * 消息里可翻译的正文：文字消息是 [visibleText]；图片 / 视频 / 文件 / 图文消息只取说明文字（`text` 部件，
 * 没有则取 content 去掉服务端占位摘要后的部分），纯附件为空串，不会把占位摘要送去翻译。保留说明文字里的换行。
 */
internal fun ChatMessage.translatableText(): String {
    if (isDeleted || isUnsupported) return visibleText()
    val media = parts.any { it.type != MessagePartType.Text } || messageType?.trim()?.lowercase() in mediaMessageTypes
    if (!media) return visibleText()
    val partText = parts.filter { it.type == MessagePartType.Text }.mapNotNull { it.text?.takeIf(String::isNotBlank) }.joinToString("\n")
    val raw = partText.ifBlank { text }
    return raw.replace(attachmentPlaceholder, "").lines().joinToString("\n") { it.trim() }.trim()
}
