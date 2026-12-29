package com.redcode.im.androidapp.feature.chat

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AppLanguage
import com.redcode.im.androidapp.ui.i18n.AppText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * 基于 TinyASR（78 语种 tinylid + 按需下载的 37 套 INT4 语言包）的端侧离线语音转文字实现。
 * - 支持录音时“按住上滑转文字”与“点击收到的语音消息气泡转文字”双场景；
 * - 自动识别语种，仅按需下载目标语言包（~31–38 MB）一次，后续同语种完全离线秒级转写。
 */
class TinyAsrVoiceTranscriber(
    private val modelManager: TinyAsrModelManager,
    private val currentLanguage: () -> AppLanguage = { AppText.currentLanguage() },
) : VoiceTranscriber {

    override fun isModelReady(): Boolean = modelManager.isRuntimeReady()

    override suspend fun prepareModel(onProgress: (Float) -> Unit) {
        val manifest = modelManager.getManifest()
        if (!manifest.enabled) {
            throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_asr_disabled))
        }
        modelManager.ensureRuntime(manifest, onProgress)
    }

    override suspend fun transcribe(
        audioPath: String,
        onProgress: (Float) -> Unit,
    ): String =
        transcribeWithStage(audioPath) { update ->
            onProgress(update.progress)
        }

    override suspend fun transcribeWithStage(
        audioPath: String,
        onUpdate: (VoiceTranscribeUpdate) -> Unit,
    ): String =
        withContext(Dispatchers.IO) {
            val manifest = modelManager.getManifest()
            if (!manifest.enabled) {
                throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_asr_disabled))
            }
            val enabledPacks = manifest.packs.filter { it.enabled }
            if (enabledPacks.isEmpty()) {
                throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_asr_disabled))
            }

            // 1. 准备 6.2 MB 共享运行时（tinylid + silero_vad + tinypar）
            val runtime =
                if (modelManager.isRuntimeReady()) {
                    modelManager.ensureRuntime(manifest)
                } else {
                    onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.PreparingRuntime, 0f))
                    modelManager.ensureRuntime(manifest) { p ->
                        onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.PreparingRuntime, p))
                    }
                }

            // 2. 解码音频为 16 kHz 单声道 float32 PCM
            onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.Transcribing, 0.05f))
            val pcm = AudioPcmDecoder.decodeTo16kMonoFloat(audioPath)
            if (pcm.isEmpty()) {
                return@withContext ""
            }

            // 3. 用 tinylid 自动识别语种，决定需要哪个语言包
            val appLang = currentLanguage()
            val candidates = TinyAsrLanguageSelector.buildCandidateList(enabledPacks, appLang)
            val detectedRaw =
                runCatching {
                    TinyAsrNative.detectLanguage(
                        lidPath = runtime.lidPath,
                        vadPath = runtime.vadPath,
                        pcm16k = pcm,
                        candidatesCsv = candidates.ifBlank { null },
                    )
                }.getOrNull()
            val detectedCode = TinyAsrTranscriptAssembler.parseDetectedLanguage(detectedRaw)?.first
            val (pack, targetLang) =
                (detectedCode?.let { TinyAsrLanguageSelector.findPackForLanguage(enabledPacks, it, appLang) })
                    ?: TinyAsrLanguageSelector.fallbackPackAndLanguage(enabledPacks, appLang)
                    ?: throw VoiceTranscriptionException(AppText.string(R.string.g1_voice_asr_disabled))

            // 4. 按需下载并校验目标语言包（已缓存则直接跳过）
            val packFile =
                if (modelManager.isPackCached(pack)) {
                    modelManager.localFileFor(pack.file)
                } else {
                    onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.DownloadingPack, 0f, pack.label))
                    modelManager.ensureLanguagePack(manifest, pack) { p ->
                        onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.DownloadingPack, p, pack.label))
                    }
                }

            // 5. 本地离线转文字
            onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.Transcribing, 0.1f, pack.label))
            val rawJson =
                TinyAsrNative.transcribeFile(
                    asrPath = packFile.absolutePath,
                    vadPath = runtime.vadPath,
                    paraPath = runtime.paraPath,
                    lang = targetLang,
                    pcm16k = pcm,
                    callback =
                        object : TinyAsrProgressCallback {
                            override fun onProgress(progress: Float) {
                                val mapped = (0.1f + progress.coerceIn(0f, 1f) * 0.9f).coerceIn(0f, 1f)
                                onUpdate(VoiceTranscribeUpdate(VoiceTranscribeStage.Transcribing, mapped, pack.label))
                            }
                        },
                )
            TinyAsrTranscriptAssembler.assemble(rawJson)
        }
}
