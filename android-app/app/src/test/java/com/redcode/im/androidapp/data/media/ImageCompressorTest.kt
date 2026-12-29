package com.redcode.im.androidapp.data.media

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * 用合成字节 + 假 [ImageCodec] 验证压缩器的纯逻辑（缩放比例、方向、格式选择、跳过与回退）。
 * 合成“图片”只保留真实文件头里压缩器会读的字段（JPEG 魔数、PNG IHDR 宽高/颜色类型、WebP 标志位）。
 * Android 侧 [AndroidImageCodec] 的 Bitmap 解码/编码由编译检查与设备冒烟覆盖
 * （android.jar 的 Bitmap 在纯 JVM 单测里不可用，项目也未引入 Robolectric）。
 */
class ImageCompressorTest {
    private fun putInt(b: ByteArray, offset: Int, value: Int) {
        for (k in 0 until 4) b[offset + k] = (value ushr (24 - 8 * k)).toByte()
    }

    private fun getInt(b: ByteArray, offset: Int): Int =
        (0 until 4).fold(0) { acc, k -> (acc shl 8) or (b[offset + k].toInt() and 0xFF) }

    /** 合成 JPEG：FF D8 FF + 宽高(各 4 字节) + 负载。 */
    private fun fakeJpeg(width: Int, height: Int, size: Int = width * height / 3): ByteArray {
        val b = ByteArray(maxOf(size, 32))
        b[0] = 0xFF.toByte(); b[1] = 0xD8.toByte(); b[2] = 0xFF.toByte()
        putInt(b, 3, width); putInt(b, 7, height)
        return b
    }

    /** 合成 PNG：签名 + IHDR（宽高在 16..23，颜色类型在 25）。 */
    private fun fakePng(width: Int, height: Int, colorType: Int, size: Int = width * height / 2): ByteArray {
        val b = ByteArray(maxOf(size, 64))
        byteArrayOf(0x89.toByte(), 'P'.code.toByte(), 'N'.code.toByte(), 'G'.code.toByte()).copyInto(b, 0)
        putInt(b, 16, width); putInt(b, 20, height)
        b[25] = colorType.toByte()
        return b
    }

    private fun dims(bytes: ByteArray): Pair<Int, Int> =
        if (bytes[0] == 0xFF.toByte()) getInt(bytes, 3) to getInt(bytes, 7) else getInt(bytes, 16) to getInt(bytes, 20)

    /** 输出体积按输出像素估算（JPEG 约 1/10，PNG 约 1/4）；orientation 由测试注入。 */
    private inner class FakeCodec(private val orientation: Int = 1) : ImageCodec {
        var lastRequest: TranscodeRequest? = null
        var transcodeCalls = 0

        override fun probe(bytes: ByteArray): ImageProbe {
            val (w, h) = dims(bytes)
            return ImageProbe(w, h, orientation)
        }

        override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray {
            transcodeCalls++
            lastRequest = request
            val pixels = request.outputWidth * request.outputHeight
            return if (request.format == ImageOutputFormat.Png) {
                fakePng(request.outputWidth, request.outputHeight, 6, pixels / 4)
            } else {
                fakeJpeg(request.outputWidth, request.outputHeight, pixels / 10)
            }
        }
    }

    @Test
    fun largeJpeg_isScaledToLongEdge1600_keepsAspectAndIsSmaller() {
        val original = fakeJpeg(3000, 2000)
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(original, "IMG_0001.JPG", "image/jpeg")
        assertTrue(result.compressed)
        assertEquals(1600, result.width)
        assertEquals(1067, result.height)
        assertEquals("image/jpeg", result.mime)
        assertEquals("IMG_0001.jpg", result.fileName)
        assertTrue("压缩后应小于原图: ${result.bytes.size} vs ${original.size}", result.bytes.size < original.size)
        assertEquals(82, codec.lastRequest?.quality)
        assertEquals(ImageOutputFormat.Jpeg, codec.lastRequest?.format)
        assertEquals(1600 to 1067, dims(result.bytes))
    }

    @Test
    fun smallImage_isNeverUpscaled() {
        val original = fakeJpeg(800, 600, size = 200_000)
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(original, "a.jpg", "image/jpeg")
        assertEquals(800, codec.lastRequest?.outputWidth)
        assertEquals(600, codec.lastRequest?.outputHeight)
        assertEquals(800, result.width)
        assertEquals(600, result.height)
    }

    @Test
    fun exactlyMaxEdge_isNotScaled() {
        val codec = FakeCodec()
        ImageCompressor(codec).compress(fakeJpeg(1600, 900, size = 100_000), "a.jpg", "image/jpeg")
        assertEquals(1600, codec.lastRequest?.outputWidth)
        assertEquals(900, codec.lastRequest?.outputHeight)
    }

    @Test
    fun exifRotate90_swapsDimensionsBeforeScaling() {
        // 原始像素 3000x2000，方向 6（顺时针 90°）=> 显示为 2000x3000 竖图，长边缩到 1600 => 1067x1600。
        val original = fakeJpeg(3000, 2000)
        val codec = FakeCodec(orientation = 6)
        val result = ImageCompressor(codec).compress(original, "p.jpg", "image/jpeg")
        assertEquals(1067, codec.lastRequest?.outputWidth)
        assertEquals(1600, codec.lastRequest?.outputHeight)
        assertEquals(6, codec.lastRequest?.exifOrientation)
        assertEquals(3000, codec.lastRequest?.sourceWidth)
        assertEquals(2000, codec.lastRequest?.sourceHeight)
        assertEquals(1067, result.width)
        assertEquals(1600, result.height)
    }

    @Test
    fun exifOrientations_1to4_keepDimensions_5to8_swap() {
        for (orientation in 1..4) {
            val codec = FakeCodec(orientation)
            ImageCompressor(codec).compress(fakeJpeg(3000, 2000), "a.jpg", null)
            assertEquals("orientation $orientation", 1600 to 1067, codec.lastRequest!!.outputWidth to codec.lastRequest!!.outputHeight)
        }
        for (orientation in 5..8) {
            val codec = FakeCodec(orientation)
            ImageCompressor(codec).compress(fakeJpeg(3000, 2000), "a.jpg", null)
            assertEquals("orientation $orientation", 1067 to 1600, codec.lastRequest!!.outputWidth to codec.lastRequest!!.outputHeight)
        }
    }

    @Test
    fun pngWithAlpha_staysPng() {
        val original = fakePng(2400, 1200, colorType = 6)
        assertTrue(hasAlphaChannel(original, detectImageKind(original)))
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(original, "shot.png", "image/png")
        assertTrue(result.compressed)
        assertEquals(ImageOutputFormat.Png, codec.lastRequest?.format)
        assertEquals("image/png", result.mime)
        assertEquals("shot.png", result.fileName)
        assertEquals(1600, result.width)
        assertEquals(800, result.height)
    }

    @Test
    fun opaquePng_convertsToJpeg() {
        val original = fakePng(2400, 1200, colorType = 2)
        assertFalse(hasAlphaChannel(original, detectImageKind(original)))
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(original, "photo.png", "image/png")
        assertTrue(result.compressed)
        assertEquals(ImageOutputFormat.Jpeg, codec.lastRequest?.format)
        assertEquals("image/jpeg", result.mime)
        assertEquals("photo.jpg", result.fileName)
        assertTrue(result.bytes.size < original.size)
    }

    @Test
    fun pngWithTrnsChunk_isTreatedAsAlpha() {
        val png = fakePng(100, 100, colorType = 3, size = 200)
        "tRNS".toByteArray().copyInto(png, 40)
        assertTrue(hasAlphaChannel(png, detectImageKind(png)))
    }

    @Test
    fun gif_isSkippedAndReturnedUntouched() {
        val gif = "GIF89a".toByteArray() + ByteArray(64) { it.toByte() }
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(gif, "a.gif", "image/gif")
        assertFalse(result.compressed)
        assertSame(gif, result.bytes)
        assertEquals("a.gif", result.fileName)
        assertEquals("image/gif", result.mime)
        assertEquals(0, codec.transcodeCalls)
    }

    @Test
    fun animatedWebpAndApng_areSkipped_staticWebpIsDetected() {
        fun webp(chunk: String, flags: Int): ByteArray {
            val b = ByteArray(40)
            "RIFF".toByteArray().copyInto(b, 0)
            "WEBP".toByteArray().copyInto(b, 8)
            chunk.toByteArray().copyInto(b, 12)
            b[20] = flags.toByte()
            return b
        }
        assertEquals(SourceImageKind.WebpAnimated, detectImageKind(webp("VP8X", 0x02)))
        assertEquals(SourceImageKind.WebpStatic, detectImageKind(webp("VP8X", 0x10)))
        assertTrue(hasAlphaChannel(webp("VP8X", 0x10), SourceImageKind.WebpStatic))
        assertFalse(hasAlphaChannel(webp("VP8 ", 0), SourceImageKind.WebpStatic))
        val animated = webp("VP8X", 0x02)
        val codec = FakeCodec()
        val result = ImageCompressor(codec).compress(animated, "a.webp", "image/webp")
        assertFalse(result.compressed)
        assertSame(animated, result.bytes)

        val apng = fakePng(2000, 2000, colorType = 6, size = 300)
        "acTL".toByteArray().copyInto(apng, 60)
        assertEquals(SourceImageKind.AnimatedPng, detectImageKind(apng))
        assertSame(apng, ImageCompressor(codec).compress(apng, "a.png", "image/png").bytes)
        assertEquals(0, codec.transcodeCalls)
    }

    @Test
    fun heic_isDetected_andConvertedToJpeg() {
        val heic = ByteArray(200_000)
        "ftyp".toByteArray().copyInto(heic, 4)
        "heic".toByteArray().copyInto(heic, 8)
        putInt(heic, 16, 0) // 合成 codec 通过自己的 probe 读尺寸；这里直接用固定探测
        assertEquals(SourceImageKind.Heic, detectImageKind(heic))
        val codec = object : ImageCodec {
            var request: TranscodeRequest? = null
            override fun probe(bytes: ByteArray) = ImageProbe(4000, 3000)
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray {
                this.request = request
                return ByteArray(1000)
            }
        }
        val result = ImageCompressor(codec).compress(heic, "IMG_1.HEIC", null)
        assertTrue(result.compressed)
        assertEquals("image/jpeg", result.mime)
        assertEquals("IMG_1.jpg", result.fileName)
        assertEquals(1600, codec.request?.outputWidth)
        assertEquals(1200, codec.request?.outputHeight)
    }

    @Test
    fun unknownBytes_areReturnedUntouched() {
        val junk = ByteArray(100) { 1 }
        val result = ImageCompressor(FakeCodec()).compress(junk, "x.bin", "application/octet-stream")
        assertFalse(result.compressed)
        assertSame(junk, result.bytes)
        assertEquals("application/octet-stream", result.mime)
    }

    @Test
    fun codecFailure_fallsBackToOriginal() {
        val original = fakeJpeg(2000, 1500)
        val throwing = object : ImageCodec {
            override fun probe(bytes: ByteArray) = ImageProbe(2000, 1500)
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray? = throw IllegalStateException("decode failed")
        }
        val r1 = ImageCompressor(throwing).compress(original, "a.jpg", "image/jpeg")
        assertFalse(r1.compressed)
        assertSame(original, r1.bytes)
        assertEquals("a.jpg", r1.fileName)
        assertEquals("image/jpeg", r1.mime)

        val oom = object : ImageCodec {
            override fun probe(bytes: ByteArray) = ImageProbe(2000, 1500)
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray? = throw OutOfMemoryError()
        }
        assertSame(original, ImageCompressor(oom).compress(original, "a.jpg", "image/jpeg").bytes)

        val nullCodec = object : ImageCodec {
            override fun probe(bytes: ByteArray): ImageProbe? = null
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray? = null
        }
        assertSame(original, ImageCompressor(nullCodec).compress(original, "a.jpg", "image/jpeg").bytes)

        val nullOutput = object : ImageCodec {
            override fun probe(bytes: ByteArray) = ImageProbe(2000, 1500)
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray? = null
        }
        assertSame(original, ImageCompressor(nullOutput).compress(original, "a.jpg", "image/jpeg").bytes)
    }

    @Test
    fun outputNotSmaller_keepsOriginalBytesAndNameButReportsOrientedSize() {
        val original = fakeJpeg(64, 32, size = 500)
        val bigger = object : ImageCodec {
            override fun probe(bytes: ByteArray) = ImageProbe(64, 32, 6)
            override fun transcode(bytes: ByteArray, request: TranscodeRequest): ByteArray = ByteArray(bytes.size + 10)
        }
        val result = ImageCompressor(bigger).compress(original, "tiny.jpg", "image/jpeg")
        assertFalse(result.compressed)
        assertSame(original, result.bytes)
        assertEquals("tiny.jpg", result.fileName)
        assertEquals(32, result.width)
        assertEquals(64, result.height)
    }

    @Test
    fun customParameters_areHonoured() {
        val codec = FakeCodec()
        ImageCompressor(codec, maxEdge = 1000, quality = 60).compress(fakeJpeg(3000, 1500), "a.jpg", null)
        assertEquals(1000, codec.lastRequest?.outputWidth)
        assertEquals(500, codec.lastRequest?.outputHeight)
        assertEquals(60, codec.lastRequest?.quality)
    }

    @Test
    fun pureHelpers() {
        assertEquals(1600 to 1067, scaledSize(3000, 2000, 1600))
        assertEquals(1067 to 1600, scaledSize(2000, 3000, 1600))
        assertEquals(1600 to 1600, scaledSize(1600, 1600, 1600))
        assertEquals(800 to 600, scaledSize(800, 600, 1600))
        assertEquals(1600 to 1, scaledSize(40000, 1, 1600))
        assertEquals(1, sampleSizeFor(1600, 1600))
        assertEquals(1, sampleSizeFor(3199, 1600))
        assertEquals(2, sampleSizeFor(3200, 1600))
        assertEquals(4, sampleSizeFor(8000, 1600))
        assertEquals("a.b.jpg", renameWithExtension("a.b.heic", "jpg"))
        assertEquals("noext.png", renameWithExtension("noext", "png"))
        assertEquals("1.5 MB", formatFileSize(1_572_864))
        assertEquals("12 KB", formatFileSize(12 * 1024))
        assertEquals("900 B", formatFileSize(900))
        assertEquals(SourceImageKind.Unknown, detectImageKind(ByteArray(20)))
    }
}
