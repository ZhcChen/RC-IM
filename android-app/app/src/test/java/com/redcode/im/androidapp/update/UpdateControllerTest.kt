package com.redcode.im.androidapp.update

import java.io.File
import java.io.IOException
import java.security.MessageDigest
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.rules.TemporaryFolder

private val PAYLOAD = ByteArray(2048) { (it % 251).toByte() }

private fun sha256(bytes: ByteArray): String =
    MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }

private class FakeSource(
    var info: AppUpdateInfo?,
) : UpdateSource {
    var failFetch = false
    var failResolve = false
    var fetchCount = 0

    override suspend fun fetchLatest(): AppUpdateInfo? {
        fetchCount++
        if (failFetch) throw IOException("offline")
        return info
    }

    override suspend fun resolveDownloadUrl(info: AppUpdateInfo): String {
        if (failResolve) throw IOException("sign failed")
        return "https://signed.example/app.apk"
    }
}

private class FakeDownloader : UpdateDownloader {
    var calls = 0
    var failWith: Exception? = null
    var content: ByteArray = PAYLOAD
    val urls = mutableListOf<String>()
    val targets = mutableListOf<File>()

    override suspend fun download(
        url: String,
        target: File,
        onProgress: (received: Long, total: Long?) -> Unit,
    ) {
        calls++
        urls += url
        targets += target
        failWith?.let { throw it }
        target.writeBytes(content)
        onProgress(content.size.toLong(), content.size.toLong())
    }
}

private class FakeInstaller : ApkInstaller {
    var allowed = true
    var settingsOpens = 0
    var settingsOpenable = true
    var installed = mutableListOf<File>()
    var result: InstallLaunchResult = InstallLaunchResult.Launched

    override fun canInstallPackages(): Boolean = allowed

    override fun openInstallPermissionSettings(): Boolean {
        settingsOpens++
        return settingsOpenable
    }

    override fun install(apk: File): InstallLaunchResult {
        installed += apk
        return result
    }
}

@OptIn(ExperimentalCoroutinesApi::class)
class UpdateControllerTest {
    @get:Rule
    val tmp = TemporaryFolder()

    private lateinit var files: UpdateFiles
    private val source = FakeSource(null)
    private val downloader = FakeDownloader()
    private val installer = FakeInstaller()
    private val prefs = InMemoryUpdatePreferences(initialAutoDownload = true)
    private val scope = CoroutineScope(Dispatchers.Unconfined)

    @Before
    fun setUp() {
        files = UpdateFiles(File(tmp.root, "updates"))
    }

    private fun controller(
        clock: () -> Long = { 0L },
        version: Long = 90,
    ) = UpdateController(
        scope = scope,
        source = source,
        downloader = downloader,
        installer = installer,
        files = files,
        preferences = prefs,
        currentVersionCode = version,
        currentVersionName = "2.0.89",
        ioDispatcher = Dispatchers.Unconfined,
        clock = clock,
    )

    private fun info(
        build: Long = 91,
        mandatory: Boolean = false,
        checksum: String? = sha256(PAYLOAD),
        size: Long? = PAYLOAD.size.toLong(),
    ) = AppUpdateInfo(
        id = "v-$build",
        version = "2.0.90",
        buildNumber = build,
        mandatory = mandatory,
        checksum = checksum,
        fileSize = size,
        downloadUrl = null,
        releaseNotes = "notes",
    )

    // ---- 检查 ----

    @Test
    fun noNewVersionEndsUpToDateAndNeverDownloads() =
        runBlocking {
            val c = controller()
            source.info = info(build = 90)
            assertTrue(c.check(manual = true))
            assertEquals(UpdateState.UpToDate, c.state.value)

            source.info = info(build = 80) // 不降级
            c.check(manual = true)
            assertEquals(UpdateState.UpToDate, c.state.value)

            source.info = null
            c.check(manual = true)
            assertEquals(UpdateState.UpToDate, c.state.value)
            assertEquals(0, downloader.calls)
        }

    @Test
    fun hasUpdateFlagIsNotTrusted_onlyBuildNumberDecides() =
        runBlocking {
            // 源端只给出 version 对象；是否更新完全由 build_number 对比决定。
            val c = controller()
            source.info = info(build = 90)
            c.check(manual = false)
            assertEquals(UpdateState.UpToDate, c.state.value)
        }

    @Test
    fun optionalUpdateAutoDownloadsAndBecomesReady() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            val state = c.state.value as UpdateState.Ready
            assertEquals(files.apk(91), state.file)
            assertTrue(state.file.isFile)
            assertEquals(1, downloader.calls)
            assertEquals("https://signed.example/app.apk", downloader.urls.single())
            // 先写 .part；成功后 .part 不再存在。
            assertEquals(files.part(91), downloader.targets.single())
            assertFalse(files.part(91).exists())
        }

    @Test
    fun autoDownloadOffOnlyOffersThenManualDownloadWorks() =
        runBlocking {
            prefs.setAutoDownload(false)
            val c = controller()
            source.info = info()
            c.check(manual = false)
            assertTrue(c.state.value is UpdateState.Available)
            assertEquals(0, downloader.calls)

            c.download()
            assertTrue(c.state.value is UpdateState.Ready)
            assertEquals(1, downloader.calls)
        }

    @Test
    fun mandatoryUpdateIgnoresAutoDownloadSwitch() =
        runBlocking {
            prefs.setAutoDownload(false)
            val c = controller()
            source.info = info(mandatory = true)
            c.check(manual = false)
            assertTrue(c.state.value is UpdateState.Ready)
            assertTrue(c.state.value.isForced)
            assertEquals(1, downloader.calls)
        }

    @Test
    fun backgroundCheckFailureIsSilentManualFailureShowsReason() =
        runBlocking {
            val c = controller()
            source.failFetch = true
            assertFalse(c.check(manual = false))
            assertEquals(UpdateState.Idle, c.state.value)

            assertFalse(c.check(manual = true))
            val failed = c.state.value as UpdateState.Failed
            assertEquals(UpdateFailureReason.Network, failed.reason)
            assertEquals(null, failed.info)
        }

    @Test
    fun backgroundFailureKeepsExistingAvailableState() =
        runBlocking {
            prefs.setAutoDownload(false)
            val c = controller()
            source.info = info()
            c.check(manual = false)
            val before = c.state.value
            source.failFetch = true
            c.check(manual = false)
            assertEquals(before, c.state.value)
        }

    // ---- 下载 ----

    @Test
    fun downloadFailureThenRetrySucceeds() =
        runBlocking {
            val c = controller()
            source.info = info()
            downloader.failWith = IOException("reset")
            c.check(manual = false)
            val failed = c.state.value as UpdateState.Failed
            assertEquals(UpdateFailureReason.Network, failed.reason)
            assertNotNull(failed.info)
            assertFalse(files.part(91).exists())

            downloader.failWith = null
            c.retry()
            assertTrue(c.state.value is UpdateState.Ready)
            assertEquals(2, downloader.calls)
        }

    @Test
    fun signedUrlResolveFailureIsNetworkError() =
        runBlocking {
            val c = controller()
            source.info = info()
            source.failResolve = true
            c.check(manual = false)
            assertEquals(UpdateFailureReason.Network, (c.state.value as UpdateState.Failed).reason)
            assertEquals(0, downloader.calls)
        }

    @Test
    fun storageErrorIsReportedAsStorage() =
        runBlocking {
            val c = controller()
            source.info = info()
            downloader.failWith = UpdateStorageException("disk full")
            c.check(manual = false)
            assertEquals(UpdateFailureReason.Storage, (c.state.value as UpdateState.Failed).reason)
            assertFalse(files.part(91).exists())
        }

    @Test
    fun missingChecksumRefusesToDownloadAndInstall() =
        runBlocking {
            val c = controller()
            source.info = info(checksum = null)
            c.check(manual = false)
            assertEquals(UpdateFailureReason.MissingChecksum, (c.state.value as UpdateState.Failed).reason)
            assertEquals(0, downloader.calls)

            source.info = info(checksum = "   ")
            c.check(manual = true)
            assertEquals(UpdateFailureReason.MissingChecksum, (c.state.value as UpdateState.Failed).reason)

            // 安装也不允许（即便磁盘上已有同名文件）。
            files.prepare(91)
            files.apk(91).writeBytes(PAYLOAD)
            c.install()
            assertTrue(installer.installed.isEmpty())
        }

    @Test
    fun checksumMismatchDeletesFile() =
        runBlocking {
            val c = controller()
            source.info = info(checksum = sha256("other".toByteArray()))
            c.check(manual = false)
            assertEquals(UpdateFailureReason.ChecksumMismatch, (c.state.value as UpdateState.Failed).reason)
            assertFalse(files.part(91).exists())
            assertFalse(files.apk(91).exists())
        }

    @Test
    fun sizeMismatchDeletesFile() =
        runBlocking {
            val c = controller()
            source.info = info(size = PAYLOAD.size + 1L)
            c.check(manual = false)
            assertEquals(UpdateFailureReason.SizeMismatch, (c.state.value as UpdateState.Failed).reason)
            assertFalse(files.part(91).exists())
            assertFalse(files.apk(91).exists())
        }

    @Test
    fun alreadyDownloadedAndValidIsReusedWithoutNetwork() =
        runBlocking {
            files.prepare(91)
            files.apk(91).writeBytes(PAYLOAD)
            val c = controller()
            source.info = info()
            c.check(manual = false)
            assertTrue(c.state.value is UpdateState.Ready)
            assertEquals(0, downloader.calls)
        }

    @Test
    fun corruptedExistingFileIsDeletedAndRedownloaded() =
        runBlocking {
            files.prepare(91)
            files.apk(91).writeBytes(ByteArray(PAYLOAD.size) { 7 })
            val c = controller()
            source.info = info()
            c.check(manual = false)
            assertTrue(c.state.value is UpdateState.Ready)
            assertEquals(1, downloader.calls)
            assertEquals(sha256(PAYLOAD), UpdatePackageVerifier.sha256Hex(files.apk(91)))
        }

    @Test
    fun upToDateCleansLeftoverUpdateFiles() =
        runBlocking {
            files.prepare(91)
            files.apk(91).writeBytes(PAYLOAD)
            val c = controller(version = 91)
            source.info = info(build = 91)
            c.check(manual = false)
            assertEquals(UpdateState.UpToDate, c.state.value)
            assertFalse(files.directory(91).exists())
        }

    // ---- 安装 ----

    @Test
    fun installRevalidatesAndRejectsTamperedFile() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            val ready = c.state.value as UpdateState.Ready
            ready.file.writeBytes(ByteArray(PAYLOAD.size) { 1 }) // 篡改（长度不变）

            c.install()
            assertEquals(UpdateFailureReason.ChecksumMismatch, (c.state.value as UpdateState.Failed).reason)
            assertTrue(installer.installed.isEmpty())
            assertFalse(ready.file.exists())
        }

    @Test
    fun installRejectsTruncatedFile() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            (c.state.value as UpdateState.Ready).file.writeBytes(PAYLOAD.copyOf(10))
            c.install()
            assertEquals(UpdateFailureReason.SizeMismatch, (c.state.value as UpdateState.Failed).reason)
            assertTrue(installer.installed.isEmpty())
        }

    @Test
    fun installReportsMissingFile() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            (c.state.value as UpdateState.Ready).file.delete()
            c.install()
            assertEquals(UpdateFailureReason.NoPackage, (c.state.value as UpdateState.Failed).reason)
        }

    @Test
    fun installLaunchesSystemInstallerWhenAllowed() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            c.install()
            assertTrue(c.state.value is UpdateState.Installing)
            assertEquals(listOf(files.apk(91)), installer.installed)

            // 用户在系统安装器里取消，回到前台：恢复为可再次安装。
            c.onForeground()
            assertTrue(c.state.value is UpdateState.Ready)
        }

    @Test
    fun missingInstallPermissionSendsUserToSettingsAndResumesAfterGrant() =
        runBlocking {
            installer.allowed = false
            val c = controller()
            source.info = info()
            c.check(manual = false)
            c.install()
            assertEquals(1, installer.settingsOpens)
            assertTrue((c.state.value as UpdateState.Ready).awaitingInstallPermission)
            assertTrue(installer.installed.isEmpty())

            installer.allowed = true // 用户在设置里授权后回到应用
            c.onForeground()
            assertTrue(c.state.value is UpdateState.Installing)
            assertEquals(1, installer.installed.size)
        }

    @Test
    fun returningWithoutPermissionFailsAndRetryReopensSettings() =
        runBlocking {
            installer.allowed = false
            val c = controller()
            source.info = info()
            c.check(manual = false)
            c.install()
            c.onForeground()
            assertEquals(UpdateFailureReason.InstallPermissionDenied, (c.state.value as UpdateState.Failed).reason)

            c.retry()
            assertEquals(2, installer.settingsOpens)
            assertTrue((c.state.value as UpdateState.Ready).awaitingInstallPermission)
        }

    @Test
    fun settingsCannotBeOpenedFailsWithPermissionDenied() =
        runBlocking {
            installer.allowed = false
            installer.settingsOpenable = false
            val c = controller()
            source.info = info()
            c.check(manual = false)
            c.install()
            assertEquals(UpdateFailureReason.InstallPermissionDenied, (c.state.value as UpdateState.Failed).reason)
        }

    @Test
    fun installerLaunchFailureIsInstallFailedAndRetryable() =
        runBlocking {
            val c = controller()
            source.info = info()
            c.check(manual = false)
            installer.result = InstallLaunchResult.Failed("no activity")
            c.install()
            val failed = c.state.value as UpdateState.Failed
            assertEquals(UpdateFailureReason.InstallFailed, failed.reason)

            installer.result = InstallLaunchResult.Launched
            c.retry()
            assertTrue(c.state.value is UpdateState.Installing)
            assertEquals(2, installer.installed.size)
        }

    // ---- 调度 ----

    @Test
    fun checkIfDueSkipsWithinIntervalAndRunsAfter() =
        runBlocking {
            var now = 1_000L
            val c = controller(clock = { now })
            source.info = info(build = 90)
            assertTrue(c.checkIfDue())
            assertEquals(1, source.fetchCount)

            now += UpdateScheduler.DEFAULT_INTERVAL_MILLIS - 1
            c.checkIfDue()
            assertEquals(1, source.fetchCount)

            now += 1
            c.checkIfDue()
            assertEquals(2, source.fetchCount)
        }

    @Test
    fun schedulerFirstChecksAfter8SecondsThenEvery6Hours() =
        runTest {
            val c = controller(clock = { testScheduler.currentTime })
            source.info = info(build = 90)
            val job = launch { UpdateScheduler(c).run() }

            advanceTimeBy(7_999)
            assertEquals(0, source.fetchCount)
            advanceTimeBy(2)
            assertEquals(1, source.fetchCount)

            advanceTimeBy(UpdateScheduler.DEFAULT_INTERVAL_MILLIS - 1_000)
            assertEquals(1, source.fetchCount)
            advanceTimeBy(2_000)
            assertEquals(2, source.fetchCount)
            job.cancel()
        }

    @Test
    fun schedulerRetriesSoonerAfterFailedBackgroundCheck() =
        runTest {
            val c = controller(clock = { testScheduler.currentTime })
            source.failFetch = true
            val job = launch { UpdateScheduler(c).run() }
            advanceTimeBy(8_001)
            assertEquals(1, source.fetchCount)
            assertEquals(UpdateState.Idle, c.state.value)

            advanceTimeBy(UpdateScheduler.DEFAULT_RETRY_DELAY_MILLIS + 1)
            assertEquals(2, source.fetchCount)
            job.cancel()
        }

    @Test
    fun dismissOnlyAppliesToOptionalUpdates() =
        runBlocking {
            prefs.setAutoDownload(false)
            val c = controller()
            source.info = info()
            c.check(manual = false)
            c.dismiss()
            assertEquals(91L, c.dismissedBuild.value)

            val forced = controller()
            source.info = info(mandatory = true)
            forced.check(manual = false)
            forced.dismiss()
            assertEquals(null, forced.dismissedBuild.value)
        }

    // ---- Google Play 渠道：不下载、不安装，只跳转商店 ----

    private class FakeStore : StoreLauncher {
        var opens = 0
        var openable = true

        override fun openStorePage(): Boolean {
            opens++
            return openable
        }
    }

    private val store = FakeStore()

    private fun playController(version: Long = 90) =
        UpdateController(
            scope = scope,
            source = source,
            downloader = downloader,
            installer = installer,
            files = files,
            preferences = prefs,
            currentVersionCode = version,
            currentVersionName = "2.0.89",
            ioDispatcher = Dispatchers.Unconfined,
            clock = { 0L },
            distribution = UpdateDistribution.Play,
            storeLauncher = store,
        )

    private fun assertNoSelfUpdate() {
        assertEquals(0, downloader.calls)
        assertTrue(installer.installed.isEmpty())
        assertEquals(0, installer.settingsOpens)
        assertFalse(File(tmp.root, "updates").exists() && File(tmp.root, "updates").list().orEmpty().isNotEmpty())
    }

    @Test
    fun playChannel_newVersionOnlyAnnouncesEvenWithAutoDownload() =
        runBlocking {
            prefs.setAutoDownload(true)
            val c = playController()
            source.info = info(checksum = null, size = null)
            assertTrue(c.check(manual = false))
            assertEquals(UpdateState.Available(source.info!!), c.state.value)
            assertEquals(0, store.opens)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_updateActionOpensStoreInsteadOfDownloading() =
        runBlocking {
            val c = playController()
            source.info = info()
            c.check(manual = true)

            c.download()
            assertEquals(1, store.opens)
            assertEquals(UpdateState.Available(source.info!!), c.state.value)

            c.install()
            assertEquals(2, store.opens)
            // 非失败状态下的“重试”等于重新检查，不会自行打开商店。
            c.retry()
            assertEquals(2, store.opens)
            assertEquals(2, source.fetchCount)
            assertEquals(UpdateState.Available(source.info!!), c.state.value)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_mandatoryUpdateIsForcedButOnlyLeadsToStore() =
        runBlocking {
            val c = playController()
            source.info = info(mandatory = true)
            c.check(manual = false)
            assertTrue(c.state.value.isForced)
            assertTrue(c.state.value is UpdateState.Available)
            assertEquals(0, store.opens)

            c.download()
            assertEquals(1, store.opens)
            assertTrue(c.state.value.isForced)
            c.dismiss()
            assertEquals(null, c.dismissedBuild.value)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_storeUnavailableFailsAndRetryOpensStoreAgain() =
        runBlocking {
            val c = playController()
            source.info = info()
            c.check(manual = true)
            store.openable = false
            c.download()
            val failed = c.state.value as UpdateState.Failed
            assertEquals(UpdateFailureReason.StoreUnavailable, failed.reason)
            assertEquals(source.info, failed.info)

            store.openable = true
            c.retry()
            assertEquals(2, store.opens)
            assertEquals(UpdateState.Available(source.info!!), c.state.value)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_launcherExceptionBecomesStoreUnavailable() =
        runBlocking {
            val c =
                UpdateController(
                    scope = scope,
                    source = source,
                    downloader = downloader,
                    installer = installer,
                    files = files,
                    preferences = prefs,
                    currentVersionCode = 90,
                    currentVersionName = "2.0.89",
                    ioDispatcher = Dispatchers.Unconfined,
                    distribution = UpdateDistribution.Play,
                    storeLauncher = { throw SecurityException("blocked") },
                )
            source.info = info()
            c.check(manual = true)
            c.download()
            assertEquals(UpdateFailureReason.StoreUnavailable, (c.state.value as UpdateState.Failed).reason)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_noVersionOrOlderMeansUpToDateAndForegroundIsNoop() =
        runBlocking {
            val c = playController()
            source.info = null
            assertTrue(c.check(manual = true))
            assertEquals(UpdateState.UpToDate, c.state.value)
            c.download()
            c.onForeground()
            assertEquals(UpdateState.UpToDate, c.state.value)
            assertEquals(0, store.opens)
            assertNoSelfUpdate()
        }

    @Test
    fun playChannel_requiresStoreLauncher() {
        val error =
            runCatching {
                UpdateController(
                    scope = scope,
                    source = source,
                    downloader = downloader,
                    installer = installer,
                    files = files,
                    preferences = prefs,
                    currentVersionCode = 90,
                    currentVersionName = "2.0.89",
                    distribution = UpdateDistribution.Play,
                )
            }.exceptionOrNull()
        assertTrue(error is IllegalArgumentException)
    }

    @Test
    fun directChannelIsDefaultAndKeepsSelfUpdate() =
        runBlocking {
            val c = controller()
            assertEquals(UpdateDistribution.Direct, c.distribution)
            source.info = info()
            c.check(manual = false)
            assertTrue(c.state.value is UpdateState.Ready)
            assertEquals(1, downloader.calls)
        }

    @Test
    fun distributionParsingAndChannels() {
        assertEquals(UpdateDistribution.Direct, UpdateDistribution.fromBuildValue("direct"))
        assertEquals(UpdateDistribution.Play, UpdateDistribution.fromBuildValue(" PLAY "))
        assertTrue(runCatching { UpdateDistribution.fromBuildValue("amazon") }.isFailure)
        assertEquals("stable", UpdateDistribution.Direct.versionChannel)
        assertEquals("google-play", UpdateDistribution.Play.versionChannel)
        assertTrue(UpdateDistribution.Direct.selfUpdates)
        assertFalse(UpdateDistribution.Play.selfUpdates)
        assertEquals("market://details?id=com.imchatly.redcodeim", PlayStoreLinks.marketUri("com.imchatly.redcodeim"))
        assertEquals(
            "https://play.google.com/store/apps/details?id=com.imchatly.redcodeim",
            PlayStoreLinks.webUri("com.imchatly.redcodeim"),
        )
    }
}
