package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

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
