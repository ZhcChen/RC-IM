package com.redcode.im.androidapp

import android.Manifest
import android.content.pm.PackageManager
import androidx.core.content.ContextCompat
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.chat.AndroidMediaRecorderAudioRecorder
import java.io.File
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class AudioRecorderInstrumentedTest {
    @Test
    fun microphoneRecordsPlayableAudioFile() {
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        assertTrue(
            "需要先授予麦克风权限再运行本用例",
            ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) ==
                PackageManager.PERMISSION_GRANTED,
        )
        val output = File(context.cacheDir, "voice-test/voice-${System.currentTimeMillis()}.m4a")
        val recorder = AndroidMediaRecorderAudioRecorder(context)

        runBlocking {
            recorder.start(output.absolutePath)
            delay(1_500)
            val result = recorder.stop()

            assertTrue("录音时长异常", result.durationMs >= 500)
        }

        assertTrue("录音文件未生成", output.exists() && output.length() > 0)
        output.delete()
    }
}
