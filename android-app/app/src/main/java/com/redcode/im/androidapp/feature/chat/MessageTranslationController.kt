package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.core.model.ChatMessage
import com.redcode.im.androidapp.core.model.pollId
import com.redcode.im.androidapp.data.preferences.TranslationConsentStore
import com.redcode.im.androidapp.data.translation.TranslationContextMessage
import com.redcode.im.androidapp.data.translation.TranslationFailure
import com.redcode.im.androidapp.data.translation.TranslationFailureKind
import com.redcode.im.androidapp.data.translation.TranslationLanguage
import com.redcode.im.androidapp.data.translation.TranslationRepository
import com.redcode.im.androidapp.data.translation.hasTranslatableText
import com.redcode.im.androidapp.data.translation.isOnlyProtectedSpans
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

enum class TranslationPhase { Loading, Success, Failed }

/** 一条消息当前的译文状态。`original` 用于判断消息被编辑后译文是否已过期。 */
data class MessageTranslation(
    val original: String,
    val source: TranslationLanguage,
    val target: TranslationLanguage,
    val phase: TranslationPhase,
    val text: String? = null,
    val failure: TranslationFailureKind? = null,
    val collapsed: Boolean = false,
    val context: List<TranslationContextMessage> = emptyList(),
)

/** 首次使用前需要用户确认的说明；确认前不会向服务器发送任何文字。 */
data class PendingTranslationDisclosure(
    val messageId: String,
    val original: String,
    val source: TranslationLanguage,
    val target: TranslationLanguage,
    val context: List<TranslationContextMessage> = emptyList(),
)

data class TranslationUiState(
    /** 服务端翻译是否可用（已启用、非全局 E2EE）。 */
    val available: Boolean = false,
    /**
     * 可用性查询本身失败（网络错误 / 服务端暂不可用）：不等于服务端明确不可用，菜单仍显示“翻译”，
     * 点击时提示稍后重试；服务端明确 available=false 或 E2EE 时不会置位。
     */
    val availabilityUnknown: Boolean = false,
    val items: Map<String, MessageTranslation> = emptyMap(),
    val pendingDisclosure: PendingTranslationDisclosure? = null,
    /** 首次使用说明已确认；确认后让自动翻译的合并流重新评估当前可见消息。 */
    val disclosureAccepted: Boolean = false,
) {
    /** 消息菜单是否显示“翻译”：确认可用，或可用性未知（查询失败）。 */
    val menuOffered: Boolean get() = available || availabilityUnknown
}

/**
 * 聊天页的消息翻译：入口判断、首次使用说明、请求与重试、译文状态。
 *
 * 只翻译消息的可见正文（附件消息只取说明文字，不碰文件名）；全局 E2EE 模式下既不显示入口也不发请求。
 */
class MessageTranslationController(
    private val repository: TranslationRepository?,
    private val consentStore: TranslationConsentStore?,
    private val scope: CoroutineScope,
    private val isEndToEndEncrypted: () -> Boolean,
    private val clock: () -> Long = System::currentTimeMillis,
) {
    private val mutableState = MutableStateFlow(TranslationUiState())
    val state: StateFlow<TranslationUiState> = mutableState

    private val jobs = mutableMapOf<String, Job>()

    /** 已发起过自动翻译的“消息 id + 原文”：失败不自动重试，收起译文后也不会再翻。 */
    private val autoRequested = mutableSetOf<String>()
    private var availabilityJob: Job? = null
    private var availabilityCheckedAt: Long? = null

    /** 查询服务端是否可用。查询失败时入口保持显示（[TranslationUiState.availabilityUnknown]），较短间隔后可重查；除非 [force]，成功后一分钟内不重复查询。 */
    fun refreshAvailability(force: Boolean = false) {
        val repository = repository ?: return
        val checkedAt = availabilityCheckedAt
        val ttl = if (mutableState.value.availabilityUnknown) AVAILABILITY_FAILURE_TTL_MS else AVAILABILITY_TTL_MS
        if (!force && checkedAt != null && clock() - checkedAt < ttl) return
        if (availabilityJob?.isActive == true) return
        availabilityJob =
            scope.launch {
                var failed = false
                val available =
                    try {
                        repository.isAvailable()
                    } catch (error: CancellationException) {
                        throw error
                    } catch (error: Throwable) {
                        // 服务端明确表示未启用 / E2EE：按“不可用”隐藏入口；其余（网络错误、5xx 等）只是没查到，入口保留。
                        val kind = (error as? TranslationFailure)?.kind
                        failed = kind != TranslationFailureKind.Disabled && kind != TranslationFailureKind.E2eeDisabled
                        false
                    }
                availabilityCheckedAt = clock()
                mutableState.update { it.copy(available = available, availabilityUnknown = failed) }
            }
    }

    /** 这条消息是否应显示“翻译”入口。 */
    fun canOffer(message: ChatMessage): Boolean {
        if (repository == null || !mutableState.value.menuOffered || isEndToEndEncrypted()) return false
        // 019 FR-012：保留的原文允许翻译。
        if ((message.isDeleted && message.retainedNotice == null) || message.pollId != null || message.isUnsupported) return false
        val text = message.translatableText()
        return text.isNotBlank() && hasTranslatableText(text) && !isOnlyProtectedSpans(text)
    }

    /**
     * 用户点了“翻译”时调用：可用性已确认则返回 true 继续；仅因查询失败而显示入口时返回 false，
     * 并立刻重查一次，由界面提示“翻译服务暂时不可用，请稍后重试”。
     */
    fun beginTranslateOrNotifyUnavailable(): Boolean {
        val state = mutableState.value
        if (state.available) return true
        if (state.availabilityUnknown) refreshAvailability(force = true)
        return false
    }

    /** 当前有效的译文；消息被编辑（原文变化）后视为过期。 */
    fun translationFor(message: ChatMessage): MessageTranslation? =
        mutableState.value.items[message.id]?.takeIf { it.original == message.translatableText() }

    fun request(
        message: ChatMessage,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: List<TranslationContextMessage> = emptyList(),
    ) {
        val original = message.translatableText()
        if (original.isBlank()) return
        scope.launch {
            if (consentStore?.translationDisclosureAccepted?.first() != true) {
                mutableState.update {
                    it.copy(
                        pendingDisclosure =
                            PendingTranslationDisclosure(message.id, original, source, target, context),
                    )
                }
                return@launch
            }
            start(message.id, original, source, target, context = context)
        }
    }

    /** 用户确认首次使用说明：记住选择并执行被挂起的那次请求。 */
    fun confirmDisclosure() {
        val pending = mutableState.value.pendingDisclosure ?: return
        scope.launch {
            consentStore?.setTranslationDisclosureAccepted(true)
            mutableState.update { it.copy(pendingDisclosure = null, disclosureAccepted = true) }
            start(pending.messageId, pending.original, pending.source, pending.target, context = pending.context)
        }
    }

    /** 用户不同意：不发送任何文字，也不记住选择。 */
    fun dismissDisclosure() {
        mutableState.update { it.copy(pendingDisclosure = null) }
    }

    /**
     * 接收自动翻译（019 FR-030）：没有译文记录的候选消息直接翻译，不弹窗。
     * 首次使用说明尚未确认时不发送任何文字（等用户手动翻译一次确认后才会自动翻）；
     * 失败静默丢弃、不自动重试（用户仍可从消息菜单手动翻译）；服务端未启用 / E2EE 时整体停用。
     */
    fun autoTranslate(candidates: List<AutoTranslateCandidate>) {
        if (repository == null || !mutableState.value.available || isEndToEndEncrypted()) return
        val fresh =
            synchronized(autoRequested) {
                candidates.filter { candidate ->
                    translationFor(candidate.message) == null &&
                        jobs[candidate.message.id]?.isActive != true &&
                        autoRequested.add(autoKey(candidate.message))
                }
            }
        if (fresh.isEmpty()) return
        scope.launch {
            if (consentStore?.translationDisclosureAccepted?.first() != true) {
                synchronized(autoRequested) { fresh.forEach { autoRequested.remove(autoKey(it.message)) } }
                return@launch
            }
            fresh.forEach {
                start(
                    it.message.id,
                    it.message.translatableText(),
                    it.source,
                    it.target,
                    context = it.context,
                    silent = true,
                )
            }
        }
    }

    private fun autoKey(message: ChatMessage): String = message.id + "\u0000" + message.translatableText()

    fun retry(messageId: String) {
        val item = mutableState.value.items[messageId] ?: return
        if (item.phase != TranslationPhase.Failed) return
        start(messageId, item.original, item.source, item.target, context = item.context)
    }

    fun toggleCollapsed(messageId: String) {
        mutableState.update { state ->
            val item = state.items[messageId] ?: return@update state
            state.copy(items = state.items + (messageId to item.copy(collapsed = !item.collapsed)))
        }
    }

    private fun start(
        messageId: String,
        original: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        context: List<TranslationContextMessage> = emptyList(),
        silent: Boolean = false,
    ) {
        jobs.remove(messageId)?.cancel()
        if (isEndToEndEncrypted()) {
            if (!silent) fail(messageId, original, source, target, TranslationFailureKind.E2eeDisabled, context)
            return
        }
        val repository = repository ?: return
        mutableState.update {
            it.copy(
                items =
                    it.items +
                        (messageId to MessageTranslation(original, source, target, TranslationPhase.Loading, context = context)),
            )
        }
        jobs[messageId] =
            scope.launch {
                try {
                    val result = repository.translate(original, source, target, context)
                    if (silent && result.text.trim() == original.trim()) {
                        mutableState.update { it.copy(items = it.items - messageId) }
                        return@launch
                    }
                    mutableState.update {
                        it.copy(
                            items =
                                it.items +
                                    (
                                        messageId to
                                            MessageTranslation(
                                                original = original,
                                                source = source,
                                                target = target,
                                                phase = TranslationPhase.Success,
                                                text = result.text,
                                                context = context,
                                            )
                                    ),
                        )
                    }
                } catch (error: CancellationException) {
                    throw error
                } catch (error: Throwable) {
                    val kind = (error as? TranslationFailure)?.kind ?: TranslationFailureKind.Unknown
                    if (silent) dropSilently(messageId, kind) else fail(messageId, original, source, target, kind, context)
                }
            }
    }

    /** 自动翻译失败：不在气泡里留错误；服务端未启用 / E2EE 时关闭入口。 */
    private fun dropSilently(messageId: String, kind: TranslationFailureKind) {
        mutableState.update {
            it.copy(
                available = it.available && kind != TranslationFailureKind.Disabled && kind != TranslationFailureKind.E2eeDisabled,
                items = it.items - messageId,
            )
        }
    }

    private fun fail(
        messageId: String,
        original: String,
        source: TranslationLanguage,
        target: TranslationLanguage,
        kind: TranslationFailureKind,
        context: List<TranslationContextMessage> = emptyList(),
    ) {
        mutableState.update {
            it.copy(
                // 服务端未启用或处于 E2EE 时，入口对所有消息都不再可用。
                available = it.available && kind != TranslationFailureKind.Disabled && kind != TranslationFailureKind.E2eeDisabled,
                items =
                    it.items +
                        (
                            messageId to
                                MessageTranslation(
                                    original,
                                    source,
                                    target,
                                    TranslationPhase.Failed,
                                    failure = kind,
                                    context = context,
                                )
                        ),
            )
        }
    }

    private companion object {
        const val AVAILABILITY_TTL_MS = 60_000L
        const val AVAILABILITY_FAILURE_TTL_MS = 10_000L
    }
}
