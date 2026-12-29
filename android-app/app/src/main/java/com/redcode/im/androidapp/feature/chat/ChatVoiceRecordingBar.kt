package com.redcode.im.androidapp.feature.chat

// v3 “按住说话”录音条（垃圾桶 / 绿色录音胶囊 / 发送圆钮）已随 v3 语音输入模式删除（011 T031）；
// v4 录音覆盖层见 `v4/V4ComposerPanels.kt`。这里只保留仍被单测覆盖的时长计算。

/** 录音中已用秒数（纯计算，便于单测）：未开始为 0，时钟回拨不为负。 */
internal fun voiceRecordingElapsedSeconds(startedAtMillis: Long?, nowMillis: Long): Int =
    startedAtMillis?.let { ((nowMillis - it) / 1_000L).coerceAtLeast(0L).toInt() } ?: 0

/** 录音条时长文案：m:ss。 */
internal fun formatVoiceBarDuration(totalSeconds: Int): String {
    val safe = totalSeconds.coerceAtLeast(0)
    return "${safe / 60}:${(safe % 60).toString().padStart(2, '0')}"
}
