package com.redcode.im.androidapp.data

import com.redcode.im.androidapp.data.media.thumbnailSampleSize
import com.redcode.im.androidapp.data.media.isValidThumbnail
import com.redcode.im.androidapp.feature.chat.requiresImageThumbnail
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Assert.assertEquals
import org.junit.Test

class ThumbnailSizingTest {
    @Test fun supportedMediaRequiresGenerationButUnknownTypesKeepOriginalFallback() {
        assertTrue(requiresImageThumbnail("image/jpeg"))
        assertTrue(requiresImageThumbnail("image/png"))
        assertFalse(requiresImageThumbnail("image/svg+xml"))
        assertFalse(requiresImageThumbnail("application/pdf"))
        assertFalse(isValidThumbnail(byteArrayOf()))
        assertFalse(isValidThumbnail(ByteArray(1024 * 1024 + 1)))
    }

    @Test fun largePortraitAndLandscapeAreDownsampledBeforeDecode() {
        assertEquals(16, thumbnailSampleSize(12000, 8000))
        assertEquals(16, thumbnailSampleSize(8000, 12000))
        assertEquals(1, thumbnailSampleSize(480, 320))
        assertEquals(2, thumbnailSampleSize(1920, 1080))
    }
}
