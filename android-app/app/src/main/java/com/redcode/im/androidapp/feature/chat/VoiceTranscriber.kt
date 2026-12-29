package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

enum class VoiceTranscribeStage {
    PreparingRuntime,
    DownloadingPack,
    Transcribing,
}

data class VoiceTranscribeUpdate(
    val stage: VoiceTranscribeStage,
    val progress: Float = 0f,
    val packLabel: String? = null,
)

/**
 * 将本地语音文件转写为文本。实现方应自行处理模型准备、解码与推理线程。
 */
interface VoiceTranscriber {
    fun isModelReady(): Boolean = true

    suspend fun prepareModel(onProgress: (Float) -> Unit = {}) = Unit

    suspend fun transcribe(
        audioPath: String,
        onProgress: (Float) -> Unit = {},
    ): String

    suspend fun transcribeWithStage(
        audioPath: String,
        onUpdate: (VoiceTranscribeUpdate) -> Unit = {},
    ): String =
        transcribe(audioPath) { progress ->
            onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.Transcribing, progress))
        }
}

class VoiceTranscriptionException(
    message: String,
    cause: Throwable? = null,
) : Exception(message, cause)

object UnavailableVoiceTranscriber : VoiceTranscriber {
    override suspend fun transcribe(
        audioPath: String,
        onProgress: (Float) -> Unit,
    ): String {
        throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_transcribe_unsupported))
    }
}
