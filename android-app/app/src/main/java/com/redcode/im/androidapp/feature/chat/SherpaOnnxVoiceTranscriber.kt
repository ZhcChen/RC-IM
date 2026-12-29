package com.redcode.im.androidapp.feature.chat

import android.content.Context
import com.k2fsa.sherpa.onnx.FeatureConfig
import com.k2fsa.sherpa.onnx.OnlineModelConfig
import com.k2fsa.sherpa.onnx.OnlineRecognizer
import com.k2fsa.sherpa.onnx.OnlineRecognizerConfig
import com.k2fsa.sherpa.onnx.OnlineTransducerModelConfig
import com.k2fsa.sherpa.onnx.QnnConfig
import com.k2fsa.sherpa.onnx.WaveReader
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText
import java.io.File
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.OkHttpClient
import okhttp3.Request
import okio.Buffer

/**
 * sherpa-onnx Zipformer/Transducer 离线语音转文字。
 * 默认使用 small-bilingual int8（中英双语），模型放在 filesDir/models/{modelName} 下，
 * 安装包内置模型（assets/voice-model）时首次使用从 assets 展开，否则从公共模型源下载；
 * 之后设备本地推理不依赖网络。
 */
class SherpaOnnxVoiceTranscriber(
    private val context: Context,
    private val modelName: String = DEFAULT_MODEL_NAME,
) : VoiceTranscriber {
    private val modelDir: File
        get() = File(context.filesDir, "models/$modelName")

    fun modelFiles(): List<File> =
        listOf(ENCODER, DECODER, JOINER, TOKENS).map { File(modelDir, it) }

    override fun isModelReady(): Boolean = modelFiles().all { it.isFile && it.length() > 0 }

    override suspend fun prepareModel(onProgress: (Float) -> Unit) {
        if (isModelReady()) {
            onProgress(1f)
            return
        }
        withContext(Dispatchers.IO) {
            modelDir.mkdirs()
            val expectedSizes =
                mapOf(
                    ENCODER to 42_980_793L,
                    DECODER to 3_486_740L,
                    JOINER to 3_228_485L,
                    TOKENS to 56_317L,
                )
            val total = expectedSizes.values.sum()
            var completed = 0L
            if (hasBundledModel()) {
                expectedSizes.forEach { (name, expectedSize) ->
                    val target = File(modelDir, name)
                    if (!(target.isFile && target.length() == expectedSize)) {
                        copyBundledFile(name, expectedSize, target) { copied ->
                            onProgress((completed + copied).toFloat() / total)
                        }
                    }
                    completed += expectedSize
                    onProgress(completed.toFloat() / total)
                }
                return@withContext
            }
            val client =
                OkHttpClient.Builder()
                    .connectTimeout(30, TimeUnit.SECONDS)
                    .readTimeout(120, TimeUnit.SECONDS)
                    .build()
            expectedSizes.forEach { (name, expectedSize) ->
                val target = File(modelDir, name)
                if (target.isFile && target.length() == expectedSize) {
                    completed += expectedSize
                    onProgress(completed.toFloat() / total)
                    return@forEach
                }
                target.delete()
                val request =
                    Request.Builder()
                        .url("$MODEL_BASE_URL/$name")
                        .build()
                client.newCall(request).execute().use { response ->
                    check(response.isSuccessful) {
                        AppText.string(R.string.g1_model_download_failed, response.code, name)
                    }
                    val body = response.body
                    val part = File(modelDir, "$name.part")
                    part.outputStream().use { output ->
                        val source = body.source()
                        val buffer = Buffer()
                        var downloaded = 0L
                        while (true) {
                            val read = source.read(buffer, 8_192)
                            if (read == -1L) break
                            output.write(buffer.readByteArray())
                            downloaded += read
                            onProgress((completed + downloaded).toFloat() / total)
                        }
                    }
                    if (part.length() != expectedSize) {
                        part.delete()
                        error(AppText.string(R.string.g1_model_file_incomplete, name))
                    }
                    check(part.renameTo(target)) { AppText.string(R.string.g1_model_file_write_failed, name) }
                    completed += expectedSize
                    onProgress(completed.toFloat() / total)
                }
            }
        }
    }

    private fun bundledAssetPath(name: String) = "$BUNDLED_ASSET_DIR/$modelName/$name"

    /** 安装包内置了完整模型时直接从 assets 展开，不访问网络。 */
    private fun hasBundledModel(): Boolean =
        context.assets.list("$BUNDLED_ASSET_DIR/$modelName")?.toSet()
            ?.containsAll(listOf(ENCODER, DECODER, JOINER, TOKENS)) == true

    private fun copyBundledFile(
        name: String,
        expectedSize: Long,
        target: File,
        onCopied: (Long) -> Unit,
    ) {
        target.delete()
        val part = File(modelDir, "$name.part")
        var copied = 0L
        context.assets.open(bundledAssetPath(name)).use { input ->
            part.outputStream().use { output ->
                val buffer = ByteArray(64 * 1024)
                while (true) {
                    val read = input.read(buffer)
                    if (read < 0) break
                    output.write(buffer, 0, read)
                    copied += read
                    onCopied(copied)
                }
            }
        }
        if (part.length() != expectedSize) {
            part.delete()
            error(AppText.string(R.string.g1_bundled_model_incomplete, name))
        }
        check(part.renameTo(target)) { AppText.string(R.string.g1_model_file_write_failed, name) }
    }

    override suspend fun transcribe(
        audioPath: String,
        onProgress: (Float) -> Unit,
    ): String =
        withContext(Dispatchers.IO) {
            val missing =
                modelFiles()
                    .filterNot { it.isFile && it.length() > 0 }
                    .joinToString(", ") { it.name }
            if (missing.isNotEmpty()) {
                throw VoiceTranscriptionException(AppText.string(R.string.g1_offline_model_not_ready, missing))
            }

            val wavFile =
                File(context.cacheDir, "redcode-voice/transcribe-${System.currentTimeMillis()}.wav")
            try {
                M4aToWavConverter().convert(audioPath, wavFile.absolutePath)
                onProgress(0.25f)
                val wave = WaveReader.readWave(wavFile.absolutePath)
                val config =
                    OnlineRecognizerConfig(
                        featConfig = FeatureConfig(sampleRate = 16_000, featureDim = 80, dither = 0f),
                        modelConfig =
                            OnlineModelConfig(
                                transducer =
                                    OnlineTransducerModelConfig(
                                        encoder = File(modelDir, ENCODER).absolutePath,
                                        decoder = File(modelDir, DECODER).absolutePath,
                                        joiner = File(modelDir, JOINER).absolutePath,
                                        qnnConfig = QnnConfig(),
                                    ),
                                tokens = File(modelDir, TOKENS).absolutePath,
                                numThreads = 2,
                                modelType = "zipformer",
                            ),
                        enableEndpoint = false,
                    )
                val recognizer = OnlineRecognizer(null, config)
                val stream = recognizer.createStream()
                try {
                    val samples = wave.samples
                    val sampleRate = wave.sampleRate.coerceAtLeast(1)
                    val chunkSize = sampleRate * 2
                    var offset = 0
                    while (offset < samples.size) {
                        val end = minOf(offset + chunkSize, samples.size)
                        stream.acceptWaveform(samples.copyOfRange(offset, end), sampleRate)
                        while (recognizer.isReady(stream)) {
                            recognizer.decode(stream)
                        }
                        offset = end
                        onProgress(0.25f + 0.6f * offset / samples.size)
                    }
                    stream.inputFinished()
                    while (recognizer.isReady(stream)) {
                        recognizer.decode(stream)
                    }
                    onProgress(0.95f)
                    recognizer.getResult(stream).text.trim()
                } finally {
                    stream.release()
                    recognizer.release()
                }
            } finally {
                wavFile.delete()
            }
        }

    companion object {
        const val DEFAULT_MODEL_NAME =
            "sherpa-onnx-streaming-zipformer-small-bilingual-zh-en-2023-02-16"
        // 默认模型下载基址（部署自有环境时请替换为你的静态资源域名）。
        private const val MODEL_BASE_URL =
            "https://models.example.com/asr/" +
                "sherpa-onnx-streaming-zipformer-small-bilingual-zh-en-2023-02-16"
        private const val BUNDLED_ASSET_DIR = "voice-model"
        private const val ENCODER = "encoder-epoch-99-avg-1.int8.onnx"
        private const val DECODER = "decoder-epoch-99-avg-1.int8.onnx"
        private const val JOINER = "joiner-epoch-99-avg-1.int8.onnx"
        private const val TOKENS = "tokens.txt"
    }
}
