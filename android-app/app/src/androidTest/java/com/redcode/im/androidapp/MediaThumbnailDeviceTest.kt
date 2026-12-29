package com.redcode.im.androidapp

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Color
import android.media.ExifInterface
import android.net.Uri
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.redcode.im.androidapp.core.model.VideoThumbnailPayload
import com.redcode.im.androidapp.data.media.ImageThumbnailExtractor
import com.redcode.im.androidapp.data.media.VideoThumbnailExtractor
import java.io.ByteArrayOutputStream
import java.io.File
import java.nio.file.Files
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith

/** 实际 Android 解码器/Bitmap/EXIF/视频 retriever 专项；不读取持久账号或访问后端。 */
@RunWith(AndroidJUnit4::class)
class MediaThumbnailDeviceTest {
    @Test
    fun largeImageProducesDecodableJpegWithinThumbnailContract() = withFixtureDirectory { directory ->
        val payload = runBlocking { ImageThumbnailExtractor.extract(imageBytes(), directory) }
        val decoded = assertThumbnail(requireNotNull(payload))
        try {
            assertEquals(480, decoded.width)
            assertEquals(270, decoded.height)
        } finally { decoded.recycle() }
    }

    @Test
    fun imageExifRotationIsAppliedBeforeThumbnailEncoding() = withFixtureDirectory { directory ->
        val source = File(directory, "rotated-source.jpg").apply { writeBytes(imageBytes(Bitmap.CompressFormat.JPEG)) }
        ExifInterface(source.absolutePath).apply {
            setAttribute(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_ROTATE_90.toString())
            saveAttributes()
        }
        val payload = runBlocking { ImageThumbnailExtractor.extract(source.readBytes(), directory) }
        val decoded = assertThumbnail(requireNotNull(payload))
        try {
            assertEquals(270, decoded.width)
            assertEquals(480, decoded.height)
        } finally { decoded.recycle() }
    }

    @Test
    fun videoPathProducesRealDecodableFirstFrame() = withFixtureDirectory { directory ->
        val source = copyVideo(directory)
        val payload = runBlocking { VideoThumbnailExtractor.extract(context, source.absolutePath, directory) }
        assertThumbnail(requireNotNull(payload)).recycle()
        assertTrue("首帧生成不得删除原视频", source.isFile && source.length() > 0)
    }

    @Test
    fun videoFileUriProducesRealDecodableFirstFrame() = withFixtureDirectory { directory ->
        val source = copyVideo(directory)
        val payload = runBlocking { VideoThumbnailExtractor.extract(context, Uri.fromFile(source), directory) }
        assertThumbnail(requireNotNull(payload)).recycle()
    }

    @Test
    fun invalidInputsReturnNullWithoutLeavingPreviewFiles() = withFixtureDirectory { directory ->
        runBlocking {
            assertNull(ImageThumbnailExtractor.extract("not an image".toByteArray(), directory))
            assertNull(VideoThumbnailExtractor.extract(context, File(directory, "missing.mp4").absolutePath, directory))
        }
        assertTrue("失败输入不能留下伪预览", directory.listFiles().orEmpty().isEmpty())
    }

    private val context get() = InstrumentationRegistry.getInstrumentation().targetContext

    private fun withFixtureDirectory(test: (File) -> Unit) {
        val directory = Files.createTempDirectory(context.cacheDir.toPath(), "thumbnail-device-").toFile()
        try { test(directory) } finally { directory.deleteRecursively() }
    }

    private fun imageBytes(format: Bitmap.CompressFormat = Bitmap.CompressFormat.PNG): ByteArray {
        val bitmap = Bitmap.createBitmap(1920, 1080, Bitmap.Config.ARGB_8888)
        return try {
            bitmap.eraseColor(Color.rgb(40, 120, 210))
            ByteArrayOutputStream().use { output ->
                check(bitmap.compress(format, 90, output))
                output.toByteArray()
            }
        } finally { bitmap.recycle() }
    }

    private fun copyVideo(directory: File): File = File(directory, "source.mp4").apply {
        InstrumentationRegistry.getInstrumentation().context.assets.open("media-thumbnail/sample-video.mp4").use { input ->
            outputStream().use { output -> input.copyTo(output) }
        }
    }

    private fun assertThumbnail(payload: VideoThumbnailPayload): Bitmap {
        assertEquals("image/jpeg", payload.mime)
        assertTrue(payload.bytes.isNotEmpty() && payload.bytes.size <= 1_048_576)
        assertArrayEquals(payload.bytes, File(payload.localPath).readBytes())
        val bitmap = requireNotNull(BitmapFactory.decodeByteArray(payload.bytes, 0, payload.bytes.size))
        assertTrue(bitmap.width > 0 && bitmap.height > 0)
        assertTrue(maxOf(bitmap.width, bitmap.height) <= 480)
        return bitmap
    }
}
