package com.redcode.im.androidapp

import androidx.test.ext.junit.runners.AndroidJUnit4
import com.redcode.im.androidapp.feature.chat.AndroidAudioPlaybackController
import java.io.File
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

@RunWith(AndroidJUnit4::class)
class AndroidAudioPlaybackControllerTest {
    @Test
    fun pauseResumesRemainingAudioAndCompletedAudioCanReplay() = runBlocking {
        val file = File.createTempFile("playback-resume", ".wav")
        val controller = AndroidAudioPlaybackController()
        val completed = CountDownLatch(1)
        try {
            // Three seconds of silence exercise the real device decoder without microphone access.
            val samples = ByteArray(8_000 * 2 * 3)
            val header = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
                .put("RIFF".toByteArray()).putInt(36 + samples.size)
                .put("WAVEfmt ".toByteArray()).putInt(16).putShort(1).putShort(1)
                .putInt(8_000).putInt(16_000).putShort(2).putShort(16)
                .put("data".toByteArray()).putInt(samples.size).array()
            file.outputStream().use { it.write(header); it.write(samples) }
            controller.play(file.absolutePath) { completed.countDown() }
            Thread.sleep(2_000)
            withContext(Dispatchers.Main) { controller.pause() }
            assertFalse("Paused audio must not complete", completed.await(1_500, TimeUnit.MILLISECONDS))
            controller.play(file.absolutePath) { completed.countDown() }
            assertTrue("Resume must finish the remaining second, not restart all three", completed.await(2_000, TimeUnit.MILLISECONDS))

            val replayed = CountDownLatch(1)
            controller.play(file.absolutePath) { replayed.countDown() }
            assertFalse("Replay must start at the beginning", replayed.await(500, TimeUnit.MILLISECONDS))
            assertTrue(replayed.await(4_000, TimeUnit.MILLISECONDS))
        } finally {
            withContext(Dispatchers.Main) { controller.stop() }
            file.delete()
        }
    }
}
