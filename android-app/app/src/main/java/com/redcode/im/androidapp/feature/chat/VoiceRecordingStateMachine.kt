package com.redcode.im.androidapp.feature.chat

/** 语音录制阶段：Starting 表示已按下、录音器尚未真正开始（异步 start 进行中）。 */
enum class VoiceRecordingPhase { Idle, Starting, Recording }

/** 手指松开时的意图，对应覆盖层的拖拽目标。 */
enum class VoiceReleaseAction { Send, Transcribe, Cancel }

/** 状态机要求调用方执行的副作用。 */
enum class VoiceRecordingCommand {
    None,

    /** 启动录音器。 */
    StartRecorder,

    /** 丢弃录音（录音器已开始则 cancel 并删除文件）。 */
    CancelRecorder,

    /** 结束录音并作为语音消息发送。 */
    FinishAndSend,

    /** 结束录音并转文字。 */
    FinishAndTranscribe,
}

/**
 * 按住录音的纯状态机，不依赖 Android，便于单测。
 *
 * 关键竞态：录音器 start 是异步的，用户可能在它真正开始之前就松手/返回/切后台。
 * 此时不能取消 start 协程（会让已启动的录音器残留），而是记下 [pendingRelease]，
 * 等 [onStarted] 回调时立即取消录音器。
 *
 * 最大时长策略：达到 [maxDurationMs]（默认 60 秒）时自动结束并发送（FinishAndSend），
 * 与常见 IM 行为一致；手指之后再松开不会重复触发。
 */
class VoiceRecordingStateMachine(
    val maxDurationMs: Long = DEFAULT_MAX_DURATION_MS,
) {
    var phase: VoiceRecordingPhase = VoiceRecordingPhase.Idle
        private set

    private var pendingRelease: VoiceReleaseAction? = null

    /**
     * 011 T027 2b：录音锁定（上滑到“锁定”）。锁定后松手不结束录音，由覆盖层的“发送 / 取消 / 转文字”按钮结束；
     * 返回键、切后台、到达最大时长的处理与未锁定时相同。
     */
    var isLocked: Boolean = false
        private set

    val isActive: Boolean get() = phase != VoiceRecordingPhase.Idle

    /** 拖到锁定目标：只有真正在录音时才能锁定（Starting 阶段松手仍按原逻辑取消）。 */
    fun lock(): Boolean {
        if (phase != VoiceRecordingPhase.Recording) return false
        isLocked = true
        return true
    }

    fun press(): VoiceRecordingCommand {
        if (phase != VoiceRecordingPhase.Idle) return VoiceRecordingCommand.None
        phase = VoiceRecordingPhase.Starting
        pendingRelease = null
        isLocked = false
        return VoiceRecordingCommand.StartRecorder
    }

    /** 录音器已真正开始。若期间用户已松手/取消，则立即取消，不残留。 */
    fun onStarted(): VoiceRecordingCommand {
        if (phase != VoiceRecordingPhase.Starting) return VoiceRecordingCommand.CancelRecorder
        val pending = pendingRelease
        pendingRelease = null
        if (pending != null) {
            // 还没录到任何有意义的内容就松手：一律安全取消（过短的录音本来也会被丢弃）。
            phase = VoiceRecordingPhase.Idle
            return VoiceRecordingCommand.CancelRecorder
        }
        phase = VoiceRecordingPhase.Recording
        return VoiceRecordingCommand.None
    }

    fun onStartFailed() {
        phase = VoiceRecordingPhase.Idle
        pendingRelease = null
    }

    fun release(action: VoiceReleaseAction): VoiceRecordingCommand =
        when (phase) {
            VoiceRecordingPhase.Idle -> VoiceRecordingCommand.None
            VoiceRecordingPhase.Starting -> {
                pendingRelease = action
                VoiceRecordingCommand.None
            }
            VoiceRecordingPhase.Recording -> {
                // 锁定后手指松开（Send）不结束录音；取消 / 转文字照常生效。
                if (isLocked && action == VoiceReleaseAction.Send) return VoiceRecordingCommand.None
                phase = VoiceRecordingPhase.Idle
                isLocked = false
                when (action) {
                    VoiceReleaseAction.Send -> VoiceRecordingCommand.FinishAndSend
                    VoiceReleaseAction.Transcribe -> VoiceRecordingCommand.FinishAndTranscribe
                    VoiceReleaseAction.Cancel -> VoiceRecordingCommand.CancelRecorder
                }
            }
        }

    /** 返回键 / ON_STOP / 手势被系统取消 / 离开页面。 */
    fun cancel(): VoiceRecordingCommand = release(VoiceReleaseAction.Cancel)

    /** 锁定状态下点“发送”。 */
    fun sendLocked(): VoiceRecordingCommand {
        if (phase != VoiceRecordingPhase.Recording || !isLocked) return VoiceRecordingCommand.None
        phase = VoiceRecordingPhase.Idle
        isLocked = false
        return VoiceRecordingCommand.FinishAndSend
    }

    /** 定时检查；Recording 中超过最大时长则自动结束并发送。 */
    fun onTick(elapsedMs: Long): VoiceRecordingCommand {
        if (phase != VoiceRecordingPhase.Recording || elapsedMs < maxDurationMs) return VoiceRecordingCommand.None
        phase = VoiceRecordingPhase.Idle
        isLocked = false
        return VoiceRecordingCommand.FinishAndSend
    }

    companion object {
        const val DEFAULT_MAX_DURATION_MS = 60_000L
    }
}
