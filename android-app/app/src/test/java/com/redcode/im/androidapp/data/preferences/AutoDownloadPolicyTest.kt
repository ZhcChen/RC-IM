package com.redcode.im.androidapp.data.preferences

import com.redcode.im.androidapp.data.preferences.AutoDownloadPolicy.shouldAutoDownload
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 019 FR-031：自动下载矩阵的判断与本机持久化编解码。 */
class AutoDownloadPolicyTest {
    private val mb = AutoDownloadPreferences.MB

    @Test
    fun defaults_cellularImagesOnlyWithinFiveMb_wifiEverythingWithinFiftyMb() {
        val prefs = AutoDownloadPreferences()
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Image, 2 * mb, prefs))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Group, AutoDownloadMediaType.Image, 5 * mb, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Image, 5 * mb + 1, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Video, 1, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.File, 1, prefs))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Group, AutoDownloadMediaType.Video, 50 * mb, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Group, AutoDownloadMediaType.File, 51 * mb, prefs))
    }

    @Test
    fun offlineNeverDownloads_unknownSizeAllowed_noLimitAllowsAnything() {
        val prefs = AutoDownloadPreferences()
        assertFalse(shouldAutoDownload(null, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Image, 1, prefs))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Image, null, prefs))
        val unlimited = prefs.with(AutoDownloadNetwork.Wifi, prefs.wifi.copy(maxBytes = null))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Direct, AutoDownloadMediaType.File, 10_000 * mb, unlimited))
    }

    @Test
    fun roomTypeTargetsAreIndependentPerNetworkAndMedia() {
        val base = AutoDownloadPreferences()
        val prefs =
            base
                .with(AutoDownloadNetwork.Cellular, base.cellular.with(AutoDownloadMediaType.Image, AutoDownloadTargets(direct = true)))
                .with(AutoDownloadNetwork.Wifi, base.wifi.with(AutoDownloadMediaType.Video, AutoDownloadTargets(group = true)))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Image, 1, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Cellular, AutoDownloadRoomType.Group, AutoDownloadMediaType.Image, 1, prefs))
        assertFalse(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Direct, AutoDownloadMediaType.Video, 1, prefs))
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Group, AutoDownloadMediaType.Video, 1, prefs))
        // Wi-Fi 的图片不受移动数据设置影响。
        assertTrue(shouldAutoDownload(AutoDownloadNetwork.Wifi, AutoDownloadRoomType.Group, AutoDownloadMediaType.Image, 1, prefs))
    }

    @Test
    fun mediaType_classifiesByMimeAndExtension() {
        assertEquals(AutoDownloadMediaType.Image, AutoDownloadPolicy.mediaType("image/png"))
        assertEquals(AutoDownloadMediaType.Image, AutoDownloadPolicy.mediaType(null, "a.HEIC"))
        assertEquals(AutoDownloadMediaType.Video, AutoDownloadPolicy.mediaType("video/mp4"))
        assertEquals(AutoDownloadMediaType.File, AutoDownloadPolicy.mediaType("application/pdf", "a.pdf"))
        assertNull(AutoDownloadPolicy.mediaType("audio/mp4"))
    }

    @Test
    fun codec_roundTripsAndFallsBackToDefaults() {
        val prefs = AutoDownloadPreferences().with(AutoDownloadNetwork.Cellular, AutoDownloadNetworkRule(video = AutoDownloadTargets.All, maxBytes = null))
        assertEquals(prefs, AutoDownloadPreferencesCodec.decode(AutoDownloadPreferencesCodec.encode(prefs)))
        assertEquals(AutoDownloadPreferences(), AutoDownloadPreferencesCodec.decode(null))
        assertEquals(AutoDownloadPreferences(), AutoDownloadPreferencesCodec.decode("{not json"))
        assertEquals(AutoDownloadPreferences(), AutoDownloadPreferencesCodec.decode("{}"))
        val store = InMemoryAutoDownloadPreferenceStore()
        store.update { it.with(AutoDownloadNetwork.Wifi, it.wifi.copy(maxBytes = mb)) }
        assertEquals(mb, store.state.value.wifi.maxBytes)
    }
}
