package com.redcode.im.androidapp

import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.ImageDecoder
import android.net.Uri
import android.os.Build
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.google.zxing.BarcodeFormat
import com.google.zxing.EncodeHintType
import com.google.zxing.common.BitMatrix
import com.google.zxing.qrcode.QRCodeWriter
import com.redcode.im.androidapp.feature.discover.QrCodeDecoder
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test
import org.junit.runner.RunWith
import java.io.File

@RunWith(AndroidJUnit4::class)
class QrCodeDecoderInstrumentedTest {
    @Test
    fun decoderReadsGeneratedQrBitmap() {
        val payload = "11111111-1111-4111-8111-111111111111"
        val bitmap = renderQrCode(payload)

        assertEquals(payload, QrCodeDecoder.decode(bitmap))
    }

    @Test
    fun decoderReturnsNullForBlankBitmap() {
        val bitmap = Bitmap.createBitmap(64, 64, Bitmap.Config.ARGB_8888)
        bitmap.eraseColor(Color.WHITE)

        assertNull(QrCodeDecoder.decode(bitmap))
    }

    @Test
    fun extractLoginQrIdSupportsUrlAndRawUuid() {
        val raw = "11111111-1111-4111-8111-111111111111"
        assertEquals(raw, QrCodeDecoder.extractLoginQrId(raw))
        assertEquals(raw, QrCodeDecoder.extractLoginQrId("https://im.example.com/qr?session=$raw"))
        assertNull(QrCodeDecoder.extractLoginQrId("https://example.com/not-a-qr"))
    }

    @Test
    fun decoderReadsHardwareAllocatedBitmap() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.P) return
        val payload = "11111111-1111-4111-8111-111111111111"
        val context = InstrumentationRegistry.getInstrumentation().targetContext
        val sourcePng = File(context.cacheDir, "qr-hardware-source.png")
        sourcePng.outputStream().use { renderQrCode(payload).compress(Bitmap.CompressFormat.PNG, 100, it) }

        val source = ImageDecoder.createSource(context.contentResolver, Uri.fromFile(sourcePng))
        val hardware =
            ImageDecoder.decodeBitmap(source) { decoder, _, _ ->
                decoder.setAllocator(ImageDecoder.ALLOCATOR_HARDWARE)
            }

        assertEquals(Bitmap.Config.HARDWARE, hardware.config)
        assertEquals(payload, QrCodeDecoder.decode(hardware))
    }

    private fun renderQrCode(payload: String): Bitmap {
        val hints = mapOf(EncodeHintType.MARGIN to 1)
        val matrix: BitMatrix = QRCodeWriter().encode(payload, BarcodeFormat.QR_CODE, 512, 512, hints)
        val bitmap = Bitmap.createBitmap(matrix.width, matrix.height, Bitmap.Config.ARGB_8888)
        for (x in 0 until matrix.width) {
            for (y in 0 until matrix.height) {
                bitmap.setPixel(x, y, if (matrix.get(x, y)) Color.BLACK else Color.WHITE)
            }
        }
        return bitmap
    }
}
