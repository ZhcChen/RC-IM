package com.redcode.im.androidapp

import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.feature.chat.SherpaOnnxVoiceTranscriber
import com.redcode.im.androidapp.feature.chat.VoiceTranscriptionException
import java.io.File
import java.io.IOException
import java.util.UUID
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class SherpaOnnxVoiceRecoveryInstrumentedTest {
    private val context = InstrumentationRegistry.getInstrumentation().targetContext

    @Test
    fun invalidAudio_thenRepeatedTranscription_recoversAndCleansTemporaryWav() = runBlocking {
        val transcriber = readyTranscriber()
        val audio = audioFixture()
        val invalid = File.createTempFile("invalid-sherpa-", ".m4a", context.cacheDir)
        try {
            val before = temporaryWavs()
            val first = transcriber.transcribe(audio.absolutePath)
            assertChinese(first)
            assertEquals(before, temporaryWavs())
            invalid.writeBytes(byteArrayOf(0, 1, 2, 3))
            val failure = runCatching { transcriber.transcribe(invalid.absolutePath) }.exceptionOrNull()
            assertTrue("Invalid audio must fail during decoding: $failure", failure is IOException)
            assertEquals(before, temporaryWavs())
            repeat(2) {
                val recovered = transcriber.transcribe(audio.absolutePath)
                assertChinese(recovered)
                assertEquals(first, recovered)
                assertEquals(before, temporaryWavs())
            }
        } finally {
            audio.delete()
            invalid.delete()
        }
    }

    @Test
    fun missingModel_isReportedWithoutBreakingReadyTranscriber() = runBlocking {
        val ready = readyTranscriber()
        val missing = SherpaOnnxVoiceTranscriber(context, "missing-${UUID.randomUUID()}")
        val audio = audioFixture()
        try {
            assertTrue(missing.modelFiles().none { it.exists() })
            val failure = runCatching { missing.transcribe(audio.absolutePath) }.exceptionOrNull()
            assertTrue("Missing model must report a recoverable error: $failure", failure is VoiceTranscriptionException)
            assertTrue(missing.modelFiles().none { it.exists() })
            assertChinese(ready.transcribe(audio.absolutePath))
        } finally {
            audio.delete()
        }
    }

    private suspend fun readyTranscriber(): SherpaOnnxVoiceTranscriber =
        SherpaOnnxVoiceTranscriber(context).also { transcriber ->
            transcriber.prepareModel { }
            assertTrue(transcriber.isModelReady())
        }

    private fun audioFixture(): File =
        File.createTempFile("sherpa-recovery-", ".m4a", context.cacheDir).also { audio ->
            InstrumentationRegistry.getInstrumentation().context.assets
                .open("sherpa-bilingual-voice-test.m4a").use { input ->
                    audio.outputStream().use { input.copyTo(it) }
                }
        }

    private fun temporaryWavs(): Set<String> =
        File(context.cacheDir, "redcode-voice").listFiles().orEmpty()
            .filter { it.name.startsWith("transcribe-") && it.extension == "wav" }
            .map { it.name }.toSet()

    private fun assertChinese(text: String) {
        assertTrue("Transcription must contain Chinese text: $text", text.isNotBlank() && text.any { it in '\u4e00'..'\u9fff' })
    }
}
