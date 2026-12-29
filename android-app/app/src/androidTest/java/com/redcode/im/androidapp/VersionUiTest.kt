package com.redcode.im.androidapp

import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertIsDisplayed
import androidx.compose.ui.test.assertWidthIsAtLeast
import androidx.compose.ui.test.junit4.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollTo
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.size
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.update.AppUpdateInfo
import com.redcode.im.androidapp.update.ApkInstaller
import com.redcode.im.androidapp.update.InMemoryUpdatePreferences
import com.redcode.im.androidapp.update.InstallLaunchResult
import com.redcode.im.androidapp.update.UpdateController
import com.redcode.im.androidapp.update.UpdateDownloader
import com.redcode.im.androidapp.update.UpdateFiles
import com.redcode.im.androidapp.update.UpdateSource
import com.redcode.im.androidapp.update.updateInfo
import com.redcode.im.androidapp.feature.settings.v4.V4VersionPage
import com.redcode.im.androidapp.feature.settings.VersionViewModel
import com.redcode.im.androidapp.TestAppTheme as RedCodeTheme
import org.junit.Rule
import org.junit.Test

class VersionUiTest {
    @get:Rule
    val composeRule = createComposeRule()

    @Test
    fun versionScreenShowsLatestState() {
        val viewModel = VersionViewModel(controller(info = null))

        composeRule.setContent {
            RedCodeTheme {
                V4VersionPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("version-state-latest").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("已是最新版本").assertIsDisplayed()
        composeRule.onNodeWithText("当前版本 2.0.0").assertIsDisplayed()
    }

    @Test
    fun versionScreenShowsOptionalUpdate() {
        val viewModel = VersionViewModel(controller(info = updateInfo(mandatory = false)))

        composeRule.setContent {
            RedCodeTheme {
                V4VersionPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("version-state-update").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("发现新版本 2.1.0", substring = true).assertIsDisplayed()
        composeRule.onNodeWithTag("version-download").assertIsDisplayed()
        composeRule.onNodeWithTag("version-download").assertWidthIsAtLeast(156.dp)
        val button = composeRule.onNodeWithTag("version-download").fetchSemanticsNode().boundsInRoot
        val panel = composeRule.onNodeWithTag("version-content").fetchSemanticsNode().boundsInRoot
        org.junit.Assert.assertTrue("Version CTA should wrap its content", button.width < panel.width * 0.9f)
        composeRule.onNodeWithContentDescription("返回设置").assertIsDisplayed()
    }

    @Test
    fun versionScreenShowsForcedWithoutBackNavigation() {
        val viewModel = VersionViewModel(controller(info = updateInfo(mandatory = true)))

        composeRule.setContent {
            RedCodeTheme {
                V4VersionPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("version-state-update").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("必须更新到 2.1.0", substring = true).assertIsDisplayed()
        composeRule.onNodeWithText("更新完成前无法关闭此页面").assertIsDisplayed()
        composeRule.onAllNodesWithContentDescription("返回设置").assertCountEquals(0)
    }

    @Test
    fun versionScreenShowsErrorAndRetryRecovers() {
        val source = FakeSource(info = null, fail = true)
        val viewModel = VersionViewModel(controller(source))

        composeRule.setContent {
            RedCodeTheme {
                V4VersionPage(viewModel = viewModel, onBack = {})
            }
        }

        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("version-check-error").assertExists() }.isSuccess
        }
        composeRule.onNodeWithText("网络异常，请检查网络后重试。").assertIsDisplayed()

        source.fail = false
        composeRule.onNodeWithTag("version-retry").performClick()
        composeRule.waitUntil(timeoutMillis = 5_000) {
            runCatching { composeRule.onNodeWithTag("version-state-latest").assertExists() }.isSuccess
        }
    }

    @Test
    fun settingsOpensVersionPage() {
        val versionViewModel = VersionViewModel(controller(info = null))

        composeRule.setContent { V4SettingsTestHost(V4SettingsTestDeps(version = versionViewModel)) }

        composeRule.onNodeWithTag("settings-version").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("settings-version").performClick()
        composeRule.waitForIdle()
        composeRule.onNodeWithTag("version-screen").assertIsDisplayed()
    }

    @Test
    fun smallScreenForcedLongReleaseNotesKeepDownloadReachable() {
        val viewModel = VersionViewModel(
            controller(info = updateInfo(true).copy(releaseNotes = (1..60).joinToString("\n") { "第 $it 项更新说明" })),
        )
        composeRule.setContent {
            RedCodeTheme {
                Box(Modifier.size(320.dp, 480.dp)) { V4VersionPage(viewModel, onBack = {}) }
            }
        }
        composeRule.waitUntil(5_000) { viewModel.state.value.updateInfo != null }
        composeRule.onNodeWithTag("version-mark").assertIsDisplayed()
        composeRule.onNodeWithTag("version-download").performScrollTo().assertIsDisplayed()
        composeRule.onNodeWithTag("version-forced-note").performScrollTo().assertIsDisplayed()
        composeRule.onAllNodesWithContentDescription("返回设置").assertCountEquals(0)
    }

    private fun updateInfo(mandatory: Boolean): AppUpdateInfo =
        AppUpdateInfo(
            id = "version-1",
            version = "2.1.0",
            buildNumber = 21,
            mandatory = mandatory,
            checksum = "0".repeat(64),
            fileSize = 1024,
            downloadUrl = null,
            releaseNotes = "修复已知问题",
        )

    private class FakeSource(
        private val info: AppUpdateInfo?,
        var fail: Boolean = false,
    ) : UpdateSource {
        override suspend fun fetchLatest(): AppUpdateInfo? {
            if (fail) throw java.io.IOException("offline")
            return info
        }

        override suspend fun resolveDownloadUrl(info: AppUpdateInfo): String = "https://storage.test/app.apk"
    }

    private fun controller(
        source: FakeSource,
    ): UpdateController =
        UpdateController(
            scope = kotlinx.coroutines.MainScope(),
            source = source,
            downloader =
                object : UpdateDownloader {
                    override suspend fun download(url: String, target: java.io.File, onProgress: (Long, Long?) -> Unit) {
                        throw java.io.IOException("not used in UI test")
                    }
                },
            installer =
                object : ApkInstaller {
                    override fun canInstallPackages() = true

                    override fun openInstallPermissionSettings() = true

                    override fun install(apk: java.io.File) = InstallLaunchResult.Launched
                },
            files = UpdateFiles(java.io.File(System.getProperty("java.io.tmpdir"), "redcode-ui-test-updates")),
            // 自动下载关闭：界面停留在“发现新版本”，强制更新除外（本组用例不触发下载成功路径）。
            preferences = InMemoryUpdatePreferences(initialAutoDownload = false),
            currentVersionCode = 20,
            currentVersionName = "2.0.0",
        )

    private fun controller(info: AppUpdateInfo?): UpdateController = controller(FakeSource(info))
}
