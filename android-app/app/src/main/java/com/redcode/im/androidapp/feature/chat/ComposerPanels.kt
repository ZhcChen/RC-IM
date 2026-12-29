package com.redcode.im.androidapp.feature.chat

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.chat.v4.V4ChatLinearProgress
import com.redcode.im.androidapp.feature.chat.v4.V4TranscriptionPanel
import com.redcode.im.androidapp.feature.chat.v4.v4TranscriptionPanel
import com.redcode.im.androidapp.feature.chat.v4.v4TranscriptionPercent
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Button
import com.redcode.im.androidapp.ui.v4.V4ButtonKind
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass

/**
 * 语音转文字面板（v4 玻璃卡片，原型无对应设计）：准备模型（进度条 + 首次下载说明）、识别中、识别结果（可滚动文字 +
 * 说明 + “取消发送 / 直接发送”）、失败（原因 + “知道了”）。流程与按钮沿用 v3。
 */
@Composable
internal fun VoiceTranscriptionPanel(
    state: VoiceTranscriptionState,
    onSend: () -> Unit,
    onCancelSend: () -> Unit,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    val typography = V4Theme.typography
    Column(modifier.v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)) {
        AnimatedContent(
            targetState = v4TranscriptionPanel(state.phase),
            transitionSpec = {
                (fadeIn(tween(180)) + slideInVertically { it / 6 }) togetherWith
                    (fadeOut(tween(120)) + slideOutVertically { it / 6 })
            },
            label = "voice-transcription-panel-content",
        ) { panel ->
            Column(
                modifier = Modifier.fillMaxWidth().padding(16.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                when (panel) {
                    V4TranscriptionPanel.Hidden -> Unit
                    V4TranscriptionPanel.Preparing -> {
                        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                            Text(
                                appString(R.string.preparing_voice_model),
                                style = typography.md.copy(fontWeight = FontWeight.SemiBold),
                                color = colors.text,
                                modifier = Modifier.weight(1f),
                            )
                            V4Button(
                                text = appString(R.string.cancel),
                                onClick = onDismiss,
                                kind = V4ButtonKind.Text,
                                modifier = Modifier.testTag("voice-transcription-cancel"),
                            )
                        }
                        V4ChatLinearProgress(fraction = state.progress ?: 0f, height = 4.dp)
                        Text(
                            appString(R.string.first_voice_download, v4TranscriptionPercent(state.progress)),
                            style = typography.xs,
                            color = colors.textSecondary,
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }
                    V4TranscriptionPanel.Transcribing ->
                        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                            V4Spinner(size = 22.dp, strokeWidth = 2.5.dp)
                            Column(Modifier.weight(1f).padding(start = 12.dp)) {
                                Text(appString(R.string.transcribing_voice), style = typography.md.copy(fontWeight = FontWeight.SemiBold), color = colors.text)
                                Text(appString(R.string.transcription_will_appear), style = typography.xs, color = colors.textSecondary)
                            }
                            V4Button(
                                text = appString(R.string.cancel),
                                onClick = onDismiss,
                                kind = V4ButtonKind.Text,
                                modifier = Modifier.testTag("voice-transcription-cancel"),
                            )
                        }
                    V4TranscriptionPanel.Result -> {
                        Text(
                            appString(R.string.transcription_complete),
                            style = typography.md.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.text,
                            modifier = Modifier.fillMaxWidth(),
                        )
                        Text(
                            text = state.text.orEmpty(),
                            style = V4Theme.typography.message,
                            color = colors.text,
                            modifier =
                                Modifier
                                    .fillMaxWidth()
                                    .heightIn(min = 64.dp, max = 180.dp)
                                    .background(colors.controlTrack, RoundedCornerShape(14.dp))
                                    .verticalScroll(rememberScrollState())
                                    .padding(12.dp),
                        )
                        Text(
                            appString(R.string.voice_transcript_note),
                            style = typography.xs,
                            color = colors.textSecondary,
                            modifier = Modifier.fillMaxWidth().testTag("voice-transcription-note"),
                        )
                        Row(Modifier.fillMaxWidth().padding(top = 4.dp), horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                            V4Button(
                                text = appString(R.string.cancel_send),
                                onClick = onCancelSend,
                                kind = V4ButtonKind.Secondary,
                                modifier = Modifier.weight(1f).testTag("voice-transcription-cancel-send"),
                            )
                            V4Button(
                                text = appString(R.string.send_directly),
                                onClick = onSend,
                                modifier = Modifier.weight(1f).testTag("voice-transcription-send"),
                            )
                        }
                    }
                    V4TranscriptionPanel.Error -> {
                        Text(
                            appString(R.string.transcription_failed),
                            style = typography.md.copy(fontWeight = FontWeight.SemiBold),
                            color = colors.danger,
                            modifier = Modifier.fillMaxWidth(),
                        )
                        Text(
                            state.message ?: appString(R.string.transcription_failed_retry),
                            style = typography.sm,
                            color = colors.textSecondary,
                            textAlign = TextAlign.Center,
                            modifier = Modifier.fillMaxWidth(),
                        )
                        V4Button(
                            text = appString(R.string.got_it),
                            onClick = onDismiss,
                            modifier = Modifier.fillMaxWidth().padding(top = 4.dp).testTag("voice-transcription-dismiss"),
                        )
                    }
                }
            }
        }
    }
}
