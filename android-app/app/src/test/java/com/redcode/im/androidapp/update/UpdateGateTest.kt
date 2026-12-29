package com.redcode.im.androidapp.update

import com.redcode.im.androidapp.network.ClientUpgradeSignal
import java.io.File
import java.io.IOException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.runBlocking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

/** 011 T031：可选 / 强制更新判定（含 426 / 42601）与更新文案辅助函数。 */
class UpdateGateTest {
    @get:Rule
    val tmp = TemporaryFolder()

    private fun info(build: Long = 91, mandatory: Boolean = false, notes: String? = null) =
        AppUpdateInfo(
            id = "v$build",
            version = "2.5.$build",
            buildNumber = build,
            mandatory = mandatory,
            checksum = null,
            fileSize = 90_596_966,
            downloadUrl = null,
            releaseNotes = notes,
        )

    @Test
    fun evaluate_coversNoneOptionalDismissedMandatoryAndServerUpgrade() {
        assertEquals(UpdateGate.None, UpdateGate.evaluate(UpdateState.UpToDate, serverRequiresUpgrade = false, dismissedBuild = null))
        val optional = info()
        assertEquals(UpdateGate.Optional(optional), UpdateGate.evaluate(UpdateState.Available(optional), false, null))
        assertEquals(UpdateGate.None, UpdateGate.evaluate(UpdateState.Available(optional), false, dismissedBuild = 91))
        // 点过“稍后”的是别的构建号：照常提示。
        assertEquals(UpdateGate.Optional(optional), UpdateGate.evaluate(UpdateState.Available(optional), false, dismissedBuild = 90))
        val mandatory = info(mandatory = true)
        assertEquals(UpdateGate.Forced(mandatory, ForcedUpdateReason.Mandatory), UpdateGate.evaluate(UpdateState.Available(mandatory), false, dismissedBuild = 91))
        // 426 优先于可选结果，且“稍后”无效。
        assertEquals(
            UpdateGate.Forced(optional, ForcedUpdateReason.UnsupportedBuild),
            UpdateGate.evaluate(UpdateState.Available(optional), serverRequiresUpgrade = true, dismissedBuild = 91),
        )
        // 426 且还没拿到版本信息。
        assertEquals(UpdateGate.Forced(null, ForcedUpdateReason.UnsupportedBuild), UpdateGate.evaluate(UpdateState.Idle, true, null))
        assertEquals(
            UpdateGate.Forced(null, ForcedUpdateReason.UnsupportedBuild),
            UpdateGate.evaluate(UpdateState.Failed(UpdateFailureReason.Network), true, null),
        )
        // 下载中 / 已就绪仍保持同一判定。
        val downloading = UpdateState.Downloading(mandatory, 10, 100)
        assertEquals(UpdateGate.Forced(mandatory, ForcedUpdateReason.Mandatory), UpdateGate.evaluate(downloading, false, null))
    }

    @Test
    fun releaseNoteLines_stripsMarkersAndBlankLines() {
        assertEquals(listOf("修复消息同步", "新增表情", "性能优化", "纯文本"), releaseNoteLines("- 修复消息同步\n\n* 新增表情\r\n• 性能优化\n  纯文本  "))
        assertTrue(releaseNoteLines(null).isEmpty())
        assertTrue(releaseNoteLines("  \n ").isEmpty())
    }

    @Test
    fun formatUpdateSize_andPercent() {
        assertEquals("86.4 MB", formatUpdateSize(90_596_966))
        assertEquals("512 B", formatUpdateSize(512))
        assertEquals("1.5 KB", formatUpdateSize(1536))
        assertEquals("2.0 GB", formatUpdateSize(2L * 1024 * 1024 * 1024))
        assertNull(formatUpdateSize(null))
        assertNull(formatUpdateSize(0))
        assertEquals(37, UpdateState.Downloading(info(), 37, 100).percent)
        assertNull(UpdateState.Downloading(info(), 37, null).percent)
    }

    // ---- 控制器接入 426 信号 ----

    private class Source(var info: AppUpdateInfo?) : UpdateSource {
        var fetches = 0
        var fail = false

        override suspend fun fetchLatest(): AppUpdateInfo? {
            fetches++
            if (fail) throw IOException("offline")
            return info
        }

        override suspend fun resolveDownloadUrl(info: AppUpdateInfo): String = "https://x/app.apk"
    }

    private fun controller(source: Source, signal: ClientUpgradeSignal, clock: () -> Long = { 0L }) =
        UpdateController(
            scope = CoroutineScope(Dispatchers.Unconfined),
            source = source,
            downloader =
                object : UpdateDownloader {
                    override suspend fun download(url: String, target: File, onProgress: (Long, Long?) -> Unit) = throw IOException("no")
                },
            installer =
                object : ApkInstaller {
                    override fun canInstallPackages() = false

                    override fun openInstallPermissionSettings() = false

                    override fun install(apk: File): InstallLaunchResult = InstallLaunchResult.Launched
                },
            files = UpdateFiles(File(tmp.root, "u")),
            preferences = InMemoryUpdatePreferences(initialAutoDownload = false),
            currentVersionCode = 90,
            currentVersionName = "2.4.90",
            ioDispatcher = Dispatchers.Unconfined,
            clock = clock,
            upgradeSignal = signal,
        )

    @Test
    fun signal_forcesImmediately_checksOnce_andCannotBeDismissed() {
        val signal = ClientUpgradeSignal()
        val source = Source(info(build = 95))
        val c = controller(source, signal)
        assertEquals(UpdateGate.None, c.gate())
        signal.raise()
        // 收到 426 后自动检查一次以拿到版本信息。
        assertEquals(1, source.fetches)
        val gate = c.gate()
        assertTrue(gate is UpdateGate.Forced)
        assertEquals(ForcedUpdateReason.UnsupportedBuild, (gate as UpdateGate.Forced).reason)
        assertEquals(95L, gate.info?.buildNumber)
        c.dismiss()
        assertNull(c.dismissedBuild.value)
        assertTrue(c.gate() is UpdateGate.Forced)
        // 再次 426（信号仍置位）不重复请求。
        signal.raise()
        assertEquals(1, source.fetches)
    }

    @Test
    fun recheckWithoutUpdate_liftsBlockAndResetsSignal() =
        runBlocking {
            val signal = ClientUpgradeSignal()
            val source = Source(null).apply { fail = true }
            val c = controller(source, signal)
            signal.raise()
            assertEquals(UpdateGate.Forced(null, ForcedUpdateReason.UnsupportedBuild), c.gate())
            source.fail = false
            assertTrue(c.check(manual = true))
            assertEquals(UpdateGate.None, c.gate())
            assertFalse(signal.raised.value)
            // 下一次 426 会再次触发（服务端已发布新版本）。
            source.info = info(build = 96)
            signal.raise()
            assertTrue(c.gate() is UpdateGate.Forced)
        }

    @Test
    fun forcedState_isNotThrottledByCheckInterval_optionalDismissWorks() =
        runBlocking {
            val signal = ClientUpgradeSignal()
            val source = Source(info(build = 91))
            val c = controller(source, signal, clock = { 1_000L })
            assertTrue(c.check(manual = false))
            assertTrue(c.gate() is UpdateGate.Optional)
            c.dismiss()
            assertEquals(UpdateGate.None, c.gate())
            assertTrue(c.checkIfDue())
            assertEquals(1, source.fetches) // 可选状态按间隔节流
            source.info = info(build = 92, mandatory = true)
            assertTrue(c.check(manual = false))
            assertTrue(c.gate() is UpdateGate.Forced)
            c.checkIfDue()
            assertEquals(3, source.fetches) // 强制状态不节流
        }
}
