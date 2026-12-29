package com.redcode.im.androidapp.feature

import com.google.zxing.BarcodeFormat
import com.google.zxing.EncodeHintType
import com.google.zxing.qrcode.QRCodeWriter
import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import com.redcode.im.androidapp.feature.discover.QrPayload
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

/** 相机帧（亮度平面）解码：四个旋转角度都能识别群邀请链接二维码；非法尺寸直接返回 null。 */
class QrLuminanceDecodeTest {
    private val payload = "https://www.imchatly.com/g/Qm3n0b2tV1x7Yc9KpL4s_w"

    private fun luminance(width: Int, height: Int): ByteArray {
        val matrix = QRCodeWriter().encode(payload, BarcodeFormat.QR_CODE, width, height, mapOf(EncodeHintType.MARGIN to 2))
        return ByteArray(width * height) { i -> if (matrix.get(i % width, i / width)) 0 else 255.toByte() }
    }

    @Test
    fun decodesEveryRotationAndRoutesToGroupInvite() {
        val width = 240
        val height = 200
        val frame = luminance(width, height)
        listOf(0, 90, 180, 270, -90, 450).forEach { rotation ->
            val text = QrCodeDecoder.decodeLuminance(frame, width, height, rotation)
            assertEquals("rotation $rotation", payload, text)
            assertEquals(QrPayload.GroupInvite("Qm3n0b2tV1x7Yc9KpL4s_w"), QrCodeDecoder.parse(text))
        }
    }

    @Test
    fun rejectsInvalidFrames() {
        assertNull(QrCodeDecoder.decodeLuminance(ByteArray(10), 0, 10, 0))
        assertNull(QrCodeDecoder.decodeLuminance(ByteArray(10), 10, 10, 0))
        assertNull(QrCodeDecoder.decodeLuminance(ByteArray(100) { 127 }, 10, 10, 90))
    }
}
