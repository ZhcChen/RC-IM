package com.redcode.im.androidapp

import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.chat.SherpaOnnxVoiceTranscriber
import android.util.Log
import java.io.File
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Test

class SherpaOnnxVoiceTranscriberInstrumentedTest {
    @Test
    fun smallBilingualInt8Model_transcribesChineseVoiceClip() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val transcriber = SherpaOnnxVoiceTranscriber(context)
        // 首次运行自动从公共模型源下载；已推送过模型时直接复用本地缓存。
        if (!transcriber.isModelReady()) {
            runBlocking { transcriber.prepareModel { } }
        }
        assertTrue("离线语音模型未就绪", transcriber.isModelReady())

        val audio = File(context.cacheDir, "sherpa-bilingual-voice-test.m4a")
        InstrumentationRegistry.getInstrumentation().context.assets
            .open("sherpa-bilingual-voice-test.m4a")
            .use { input ->
            audio.outputStream().use { output -> input.copyTo(output) }
        }

        val text =
            runBlocking {
                transcriber.transcribe(audio.absolutePath)
            }
        Log.i(TAG, "sherpa-onnx small-bilingual 转写结果: $text")

        assertTrue("转写结果为空", text.isNotBlank())
        assertTrue("转写结果不是中文: $text", text.any { it in '\u4e00'..'\u9fff' })
    }

    companion object {
        private const val TAG = "SherpaOnnxInstrumented"
    }
}
