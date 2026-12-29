package com.redcode.im.androidapp

import android.util.Log
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.chat.SherpaOnnxVoiceTranscriber
import java.io.File
import java.security.MessageDigest
import java.util.UUID
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class SherpaOnnxModelDownloadInstrumentedTest {
    @Test
    fun freshModelDownload_verifiesBytesTranscribesAndReusesCache() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val context = instrumentation.targetContext
        val fixtureId = UUID.randomUUID().toString()
        // 独立缓存名不会改变下载源，只隔离本次验收的文件与清理范围。
        val modelName = "${SherpaOnnxVoiceTranscriber.DEFAULT_MODEL_NAME}-download-$fixtureId"
        val modelDir = File(context.filesDir, "models/$modelName")
        val audio = File(context.cacheDir, "sherpa-download-$fixtureId.m4a")
        val transcriber = SherpaOnnxVoiceTranscriber(context, modelName)
        assertFalse("测试模型目录已存在", modelDir.exists())
        try {
            assertFalse("首次下载前模型不应就绪", transcriber.isModelReady())
            val downloadProgress = mutableListOf<Float>()
            runBlocking { transcriber.prepareModel { downloadProgress.add(it) } }
            assertTrue("首次下载未报告进度", downloadProgress.isNotEmpty())
            assertTrue("下载进度越界", downloadProgress.all { it in 0f..1f })
            assertTrue("未观察到下载中的进度", downloadProgress.any { it < 1f })
            assertEquals(1f, downloadProgress.last(), 0f)
            assertTrue("下载后模型未就绪", transcriber.isModelReady())
            assertEquals(expectedModels.keys, transcriber.modelFiles().map { it.name }.toSet())
            transcriber.modelFiles().forEach { file ->
                val (size, expectedHash) = expectedModels.getValue(file.name)
                assertEquals("模型大小不符：${file.name}", size, file.length())
                assertEquals("模型 SHA-256 不符：${file.name}", expectedHash, sha256(file))
            }

            instrumentation.context.assets.open("sherpa-bilingual-voice-test.m4a").use { input ->
                audio.outputStream().use { output -> input.copyTo(output) }
            }
            val text = runBlocking { transcriber.transcribe(audio.absolutePath) }
            Log.i("SherpaModelDownload", "demo 模型首次下载后的真实转写结果: $text")
            assertTrue("转写结果为空", text.isNotBlank())
            assertTrue("转写结果不是中文: $text", text.any { it in '\u4e00'..'\u9fff' })

            val originalMetadata = transcriber.modelFiles().associate { it.name to (it.length() to it.lastModified()) }
            val cachedProgress = mutableListOf<Float>()
            runBlocking { transcriber.prepareModel { cachedProgress.add(it) } }
            // 就绪缓存分支只同步报告完成，不进入逐块下载进度或重写文件。
            assertEquals(listOf(1f), cachedProgress)
            assertEquals(originalMetadata, transcriber.modelFiles().associate { it.name to (it.length() to it.lastModified()) })
            transcriber.modelFiles().forEach { file ->
                assertEquals(expectedModels.getValue(file.name).second, sha256(file))
            }
        } finally {
            audio.delete()
            modelDir.deleteRecursively()
        }
    }

    private fun sha256(file: File): String {
        val digest = MessageDigest.getInstance("SHA-256")
        file.inputStream().use { input ->
            val buffer = ByteArray(8_192)
            while (true) {
                val size = input.read(buffer)
                if (size < 0) break
                digest.update(buffer, 0, size)
            }
        }
        return digest.digest().joinToString("") { "%02x".format(it.toInt() and 0xff) }
    }

    private val expectedModels = mapOf(
        "encoder-epoch-99-avg-1.int8.onnx" to (42_980_793L to "db6f51551762e40e549166fe041ea3e45464370b595e9ad23f06478ec3794fbb"),
        "decoder-epoch-99-avg-1.int8.onnx" to (3_486_740L to "4b618d383af304cfae281dbf0a53e8bf442c2f0502256cd5694bd6567ebdd834"),
        "joiner-epoch-99-avg-1.int8.onnx" to (3_228_485L to "bdda356d6f9b8c2d7cee9ee0e26075fa537490f7fd06520be408d287073667b9"),
        "tokens.txt" to (56_317L to "a8e0e4ec53810e433789b54a5c0134a7eaa2ffca595a6334d54c00da858841d3"),
    )
}
