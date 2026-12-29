package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.realtime.TypingUpdate
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/** 输入状态时间常量（与桌面、iOS 口径一致）。 */
object TypingTiming {
    /** 持续输入时，两次“正在输入”上报的最小间隔。 */
    const val SEND_THROTTLE_MS = 3_000L

    /** 停止输入多久后发“已停止”。 */
    const val IDLE_STOP_MS = 5_000L

    /** 服务端没给有效期时，对方“正在输入”的显示时长（服务端 `true` 固定 6000）。 */
    const val DEFAULT_EXPIRES_MS = 6_000L

    /** 有效期上限，防止异常值让“正在输入”挂住。 */
    const val MAX_EXPIRES_MS = 15_000L
}

/**
 * 本人输入状态上报：输入时发 `is_typing=true`（节流），停止输入 / 发送 / 清空 / 离开会话发 `false`。
 *
 * - [isEnabled] 为 false（隐私开关“输入状态”关闭）时不发 `true`；输入途中关掉开关，补发一次 `false`。
 * - [send] 返回是否已交给连接；未连接 / 未订阅房间时返回 false，此时不记为已上报，连接恢复后下一次输入会重新上报。
 */
class TypingReporter(
    private val scope: CoroutineScope,
    private val isEnabled: () -> Boolean,
    private val send: (isTyping: Boolean) -> Boolean,
    private val clock: () -> Long,
) {
    private var reportedTyping = false
    private var lastReportAt = 0L
    private var idleJob: Job? = null

    /** 输入框内容变化（用户输入）。空白内容等同停止输入。 */
    fun onTextChanged(text: String) {
        if (text.isBlank()) {
            stop()
            return
        }
        if (!isEnabled()) {
            stop()
            return
        }
        val now = clock()
        if (!reportedTyping || now - lastReportAt >= TypingTiming.SEND_THROTTLE_MS) {
            if (send(true)) {
                reportedTyping = true
                lastReportAt = now
            }
        }
        idleJob?.cancel()
        idleJob =
            scope.launch {
                delay(TypingTiming.IDLE_STOP_MS)
                stop()
            }
    }

    /** 发送、清空、离开会话或停止输入。只在之前上报过“正在输入”时才发 `false`。 */
    fun stop() {
        idleJob?.cancel()
        idleJob = null
        if (!reportedTyping) return
        reportedTyping = false
        send(false)
    }
}

/**
 * 对方“正在输入”：按用户记录有效期，到期自动消失；收到 `is_typing=false` 立即消失。
 * 只统计 [roomId] 内、非本人的更新。
 */
class PeerTypingTracker(
    private val scope: CoroutineScope,
    private val roomId: String,
    private val selfUserId: String,
) {
    private val state = MutableStateFlow<List<String>>(emptyList())

    /** 正在输入的用户 id，按开始输入的先后排列。 */
    val typingUserIds: StateFlow<List<String>> = state.asStateFlow()

    private val expiry = mutableMapOf<String, Job>()

    fun collect(updates: Flow<TypingUpdate>): Job = scope.launch { updates.collect { apply(it) } }

    @Synchronized
    fun apply(update: TypingUpdate) {
        if (update.roomId != roomId || update.userId == selfUserId) return
        expiry.remove(update.userId)?.cancel()
        if (!update.isTyping) {
            state.update { it - update.userId }
            return
        }
        val ttl = (update.expiresInMs.takeIf { it > 0 } ?: TypingTiming.DEFAULT_EXPIRES_MS).coerceAtMost(TypingTiming.MAX_EXPIRES_MS)
        state.update { if (update.userId in it) it else it + update.userId }
        expiry[update.userId] =
            scope.launch {
                delay(ttl)
                synchronized(this@PeerTypingTracker) {
                    expiry.remove(update.userId)
                    state.update { it - update.userId }
                }
            }
    }

    /** 离开会话 / 连接断开：清空所有人的输入状态。 */
    @Synchronized
    fun clear() {
        expiry.values.forEach(Job::cancel)
        expiry.clear()
        state.value = emptyList()
    }
}

/**
 * 标题下的“正在输入”文案：私聊只显示 [plain]；群聊用 [named] 带上最多两位输入者的名字，其余折成 “+N”。
 * [names] 只含能解析出名字的输入者，一个都解析不到时退回不带名字的 [plain]；[typingCount] 是输入者总数。
 */
internal fun typingSubtitle(
    names: List<String>,
    typingCount: Int,
    isGroup: Boolean,
    plain: String,
    named: (String) -> String,
): String? {
    if (typingCount <= 0) return null
    if (!isGroup || names.isEmpty()) return plain
    val shownNames = names.take(2)
    val extra = typingCount - shownNames.size
    val token = shownNames.joinToString(", ")
    return named(if (extra > 0) "$token +$extra" else token)
}
