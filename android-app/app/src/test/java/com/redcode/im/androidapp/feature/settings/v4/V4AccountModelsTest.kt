package com.redcode.im.androidapp.feature.settings.v4

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.e2ee.E2eeDeviceInfo
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementUiState
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.update.AppUpdateInfo
import com.redcode.im.androidapp.update.UpdateFailureReason
import com.redcode.im.androidapp.update.UpdateState
import java.io.File
import java.time.Instant
import java.time.LocalDate
import java.time.ZoneOffset
import java.util.Locale
import javax.xml.parsers.DocumentBuilderFactory
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class V4AccountModelsTest {
    private val utc = ZoneOffset.UTC
    private val now = Instant.parse("2026-11-20T10:00:00Z")

    // region 列表状态

    @Test
    fun listPhase_contentWinsThenLoadingThenErrorThenEmpty() {
        assertEquals(V4AcctListPhase.Content, v4AcctListPhase(isLoading = true, errorMessage = "x", isEmpty = false))
        assertEquals(V4AcctListPhase.Loading, v4AcctListPhase(isLoading = true, errorMessage = "x", isEmpty = true))
        assertEquals(V4AcctListPhase.Error, v4AcctListPhase(isLoading = false, errorMessage = "x", isEmpty = true))
        assertEquals(V4AcctListPhase.Empty, v4AcctListPhase(isLoading = false, errorMessage = " ", isEmpty = true))
        assertEquals(V4AcctListPhase.Empty, v4AcctListPhase(isLoading = false, errorMessage = null, isEmpty = true))
    }

    // endregion

    // region 登录设备

    @Test
    fun deviceIconAndTint_followPlatform() {
        assertEquals(R.drawable.v4_ic_smartphone, v4AcctDeviceIcon("Android"))
        assertEquals(R.drawable.v4_ic_smartphone, v4AcctDeviceIcon("ios"))
        assertEquals(R.drawable.v4_ic_laptop, v4AcctDeviceIcon("macos"))
        assertEquals(R.drawable.v4_ic_monitor, v4AcctDeviceIcon("windows"))
        assertEquals(R.drawable.v4_ic_monitor, v4AcctDeviceIcon("linux"))
        assertEquals(R.drawable.v4_ic_globe, v4AcctDeviceIcon("web"))
        assertEquals(R.drawable.v4_ic_devices, v4AcctDeviceIcon(null))
        assertEquals(V4IconTint.Green, v4AcctDeviceTint("android"))
        assertEquals(V4IconTint.Blue, v4AcctDeviceTint("IOS"))
        assertEquals(V4IconTint.Indigo, v4AcctDeviceTint("windows"))
        assertEquals(V4IconTint.Teal, v4AcctDeviceTint("web"))
        assertEquals(V4IconTint.Gray, v4AcctDeviceTint("tv"))
    }

    @Test
    fun platformLabel_keepsSystemNamesAndLocalizesWebAndUnknown() {
        assertEquals(V4AcctText.Raw("Android"), v4AcctPlatformLabel("android"))
        assertEquals(V4AcctText.Raw("iOS"), v4AcctPlatformLabel("iOS"))
        assertEquals(V4AcctText.Raw("Windows"), v4AcctPlatformLabel("windows"))
        assertEquals(V4AcctText.Raw("macOS"), v4AcctPlatformLabel("macos"))
        assertEquals(V4AcctText.Raw("Linux"), v4AcctPlatformLabel("linux"))
        assertEquals(v4AcctRes(R.string.g2_platform_web), v4AcctPlatformLabel("web"))
        assertEquals(v4AcctRes(R.string.g2_platform_unknown), v4AcctPlatformLabel(""))
        assertEquals(V4AcctText.Raw("harmony"), v4AcctPlatformLabel("harmony"))
    }

    @Test
    fun deviceName_blankOrUnknownFallsBack() {
        assertEquals(V4AcctText.Raw("Pixel 8"), v4AcctDeviceName(device("a", name = "  Pixel 8 ")))
        assertEquals(v4AcctRes(R.string.unknown_device_name), v4AcctDeviceName(device("a", name = " ")))
        assertEquals(v4AcctRes(R.string.unknown_device_name), v4AcctDeviceName(device("a", name = "Unknown")))
    }

    @Test
    fun deviceActivity_usesRelativeTimeOrRecentlyActive() {
        assertEquals(v4AcctRes(R.string.g2_recently_active), v4AcctDeviceActivity(null))
        assertTrue(v4AcctDeviceActivity("2026-01-01T00:00:00Z") is V4AcctText.Raw)
    }

    @Test
    fun splitDevices_separatesCurrentAndKeepsOrder() {
        val list = listOf(device("b"), device("a", current = true), device("c"))
        val split = v4AcctSplitDevices(list)
        assertEquals(listOf("a"), split.current.map { it.deviceId })
        assertEquals(listOf("b", "c"), split.others.map { it.deviceId })
    }

    // endregion

    // region 登录记录

    @Test
    fun historyGroups_bucketByDayAndPutUnknownLast() {
        val records = listOf(
            record("1", "2026-11-20T09:41:00Z"),
            record("x", null),
            record("2", "2026-11-20T09:05:00Z"),
            record("3", "2026-11-19T21:40:00Z"),
            record("4", "2026-11-14T18:26:00Z"),
            record("y", "not-a-date"),
        )
        val groups = v4AcctHistoryGroups(records, now = now, zone = utc, locale = Locale.US)
        assertEquals(listOf("2026-11-20", "2026-11-19", "2026-11-14", "unknown"), groups.map { it.key })
        assertEquals(listOf("1", "2"), groups[0].records.map { it.id })
        assertEquals(v4AcctRes(R.string.today), groups[0].title)
        assertEquals(v4AcctRes(R.string.g2_yesterday), groups[1].title)
        assertEquals(V4AcctText.Raw("Nov 14, 2026"), groups[2].title)
        assertEquals(v4AcctRes(R.string.g2_time_unknown), groups[3].title)
        assertEquals(listOf("x", "y"), groups[3].records.map { it.id })
    }

    @Test
    fun dayTitle_handlesTodayYesterdayAndOlder() {
        val today = LocalDate.of(2026, 11, 20)
        assertEquals(v4AcctRes(R.string.today), v4AcctDayTitle(today, today))
        assertEquals(v4AcctRes(R.string.g2_yesterday), v4AcctDayTitle(today.minusDays(1), today))
        assertTrue(v4AcctDayTitle(today.minusDays(2), today, Locale.US) is V4AcctText.Raw)
    }

    @Test
    fun historyTime_formatsHourMinuteOrUnknown() {
        assertEquals(V4AcctText.Raw("09:41"), v4AcctHistoryTime(record("1", "2026-11-20T09:41:00Z"), utc))
        assertEquals(v4AcctRes(R.string.g2_time_unknown), v4AcctHistoryTime(record("1", null), utc))
    }

    @Test
    fun historyTagAndFailureCount() {
        val ok = record("1", null)
        val reason = record("2", null, success = false, failureReason = " 密码错误 ")
        val bare = record("3", null, success = false)
        assertEquals(2, v4AcctHistoryFailureCount(listOf(ok, reason, bare)))
        assertEquals(0, v4AcctHistoryFailureCount(emptyList()))
        assertEquals(v4AcctRes(R.string.g2_login_success), v4AcctHistoryTag(ok))
        assertEquals(V4AcctText.Raw("密码错误"), v4AcctHistoryTag(reason))
        assertEquals(v4AcctRes(R.string.g2_abnormal), v4AcctHistoryTag(bare))
    }

    @Test
    fun historyDeviceLabel_prefersNameThenPlatform() {
        assertEquals(V4AcctText.Raw("Pixel"), v4AcctHistoryDeviceLabel(record("1", null, deviceName = "Pixel")))
        assertEquals(v4AcctRes(R.string.g2_client_android), v4AcctHistoryDeviceLabel(record("1", null, platform = "android")))
        assertEquals(v4AcctRes(R.string.g2_client_ios), v4AcctHistoryDeviceLabel(record("1", null, platform = "iOS")))
        assertEquals(v4AcctRes(R.string.g2_client_web), v4AcctHistoryDeviceLabel(record("1", null, platform = "web", deviceName = " ")))
        assertEquals(v4AcctRes(R.string.unknown_device_name), v4AcctHistoryDeviceLabel(record("1", null)))
    }

    @Test
    fun loginMethodAndLocation() {
        assertEquals(v4AcctRes(R.string.g2_method_password), v4AcctLoginMethod("password"))
        assertEquals(v4AcctRes(R.string.g2_method_sms), v4AcctLoginMethod("SMS"))
        assertEquals(v4AcctRes(R.string.g2_method_qr), v4AcctLoginMethod("qr"))
        assertEquals(v4AcctRes(R.string.g2_method_session_restore), v4AcctLoginMethod("websocket"))
        assertEquals(v4AcctRes(R.string.g2_method_auto_refresh), v4AcctLoginMethod("refresh"))
        assertEquals(v4AcctRes(R.string.g2_method_unknown), v4AcctLoginMethod(""))
        assertEquals(V4AcctText.Raw("oauth"), v4AcctLoginMethod("oauth"))
        assertEquals("墨西哥城", v4AcctHistoryLocation(record("1", null, city = " 墨西哥城 ")))
        assertEquals("10.0.0.1", v4AcctHistoryLocation(record("1", null, city = " ")))
    }

    // endregion

    // region 加密设备

    @Test
    fun splitE2ee_pendingSeparateCurrentFirstRevokedLast() {
        val devices = listOf(
            e2ee("r", "revoked"),
            e2ee("p", "pending_approval"),
            e2ee("o", "active"),
            e2ee("me", "active"),
        )
        val split = v4AcctSplitE2ee(devices, currentDeviceId = "me")
        assertEquals(listOf("p"), split.pending.map { it.id })
        assertEquals(listOf("me", "o", "r"), split.others.map { it.id })
    }

    @Test
    fun e2eeStatusActionAndTint() {
        assertEquals(v4AcctRes(R.string.pending_approval), v4AcctE2eeStatus("pending_approval"))
        assertEquals(v4AcctRes(R.string.active), v4AcctE2eeStatus("active"))
        assertEquals(v4AcctRes(R.string.revoked), v4AcctE2eeStatus("revoked"))
        assertEquals(V4AcctText.Raw("x"), v4AcctE2eeStatus("x"))
        assertEquals(V4AcctE2eeAction.Approve, v4AcctE2eeAction(e2ee("p", "pending_approval"), "me"))
        assertEquals(V4AcctE2eeAction.Revoke, v4AcctE2eeAction(e2ee("o", "active"), "me"))
        assertEquals(V4AcctE2eeAction.None, v4AcctE2eeAction(e2ee("me", "active"), "me"))
        assertEquals(V4AcctE2eeAction.None, v4AcctE2eeAction(e2ee("r", "revoked"), "me"))
        assertEquals(V4IconTint.Orange, v4AcctE2eeTint("pending_approval"))
        assertEquals(V4IconTint.Gray, v4AcctE2eeTint("revoked"))
        assertEquals(V4IconTint.Green, v4AcctE2eeTint("active"))
    }

    @Test
    fun e2eeSummary_matchesV3Priority() {
        val devices = listOf(e2ee("p", "pending_approval"), e2ee("a", "active"), e2ee("b", "active"))
        assertEquals(v4AcctRes(R.string.loading), v4AcctE2eeSummary(E2eeDeviceManagementUiState(isLoading = true, devices = devices)))
        assertEquals(v4AcctRes(R.string.load_failed), v4AcctE2eeSummary(E2eeDeviceManagementUiState(errorMessage = "x")))
        assertEquals(v4AcctRes(R.string.pending_approvals, 1), v4AcctE2eeSummary(E2eeDeviceManagementUiState(devices = devices)))
        assertEquals(v4AcctRes(R.string.active_devices, 2), v4AcctE2eeSummary(E2eeDeviceManagementUiState(devices = devices.drop(1))))
    }

    // endregion

    // region 修改密码 / 反馈

    @Test
    fun passwordErrorField_mapsViewModelMessagesToFields() {
        assertNull(v4AcctPasswordErrorField(null))
        assertNull(v4AcctPasswordErrorField(" "))
        listOf(
            R.string.g2_new_password_too_short,
            R.string.g2_new_password_need_mix,
            R.string.g2_new_password_no_space,
            R.string.g2_new_password_same,
        ).forEach { assertEquals(V4AcctPasswordField.New, v4AcctPasswordErrorField(AppText.string(it))) }
        assertEquals(V4AcctPasswordField.Confirm, v4AcctPasswordErrorField(AppText.string(R.string.g2_new_password_mismatch)))
        assertEquals(V4AcctPasswordField.Current, v4AcctPasswordErrorField("当前密码错误"))
    }

    @Test
    fun counter_formatsLengthAndMax() {
        assertEquals("0/1000", v4AcctCounter(0, V4AcctFeedbackMaxLength))
        assertEquals("12/500", v4AcctCounter(12, 500))
    }

    // endregion

    // region 关于 / 版本

    @Test
    fun updatePhase_mapsEveryUpdateState() {
        val info = update(mandatory = false)
        val file = File("update.apk")
        assertEquals(V4AcctUpdatePhase.Checking, v4AcctUpdatePhase(UpdateState.Idle))
        assertEquals(V4AcctUpdatePhase.Checking, v4AcctUpdatePhase(UpdateState.Checking(manual = true)))
        assertEquals(V4AcctUpdatePhase.UpToDate, v4AcctUpdatePhase(UpdateState.UpToDate))
        assertEquals(V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Idle), v4AcctUpdatePhase(UpdateState.Available(info)))
        assertEquals(
            V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Downloading(46)),
            v4AcctUpdatePhase(UpdateState.Downloading(info, received = 46, total = 100)),
        )
        assertEquals(
            V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Downloading(null)),
            v4AcctUpdatePhase(UpdateState.Downloading(info, received = 46, total = null)),
        )
        assertEquals(V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Ready(true)), v4AcctUpdatePhase(UpdateState.Ready(info, file, awaitingInstallPermission = true)))
        assertEquals(V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Installing), v4AcctUpdatePhase(UpdateState.Installing(info, file)))
        assertEquals(
            V4AcctUpdatePhase.Available(info, V4AcctUpdateStage.Failed(UpdateFailureReason.ChecksumMismatch)),
            v4AcctUpdatePhase(UpdateState.Failed(UpdateFailureReason.ChecksumMismatch, info)),
        )
        assertEquals(V4AcctUpdatePhase.CheckFailed(UpdateFailureReason.Network), v4AcctUpdatePhase(UpdateState.Failed(UpdateFailureReason.Network)))
    }

    @Test
    fun availablePhase_forcedFollowsMandatory() {
        assertTrue((v4AcctUpdatePhase(UpdateState.Available(update(mandatory = true))) as V4AcctUpdatePhase.Available).forced)
    }

    @Test
    fun percentAndFileSize() {
        assertNull(v4AcctPercent(null))
        assertEquals(0, v4AcctPercent(-1f))
        assertEquals(100, v4AcctPercent(2f))
        assertEquals(46, v4AcctPercent(0.46f))
        assertNull(v4AcctFileSize(null))
        assertNull(v4AcctFileSize(0))
        assertEquals("86.4 MB", v4AcctFileSize((86.4 * 1024 * 1024).toLong()))
        assertEquals("512 KB", v4AcctFileSize(512L * 1024))
    }

    // endregion

    // region 文案资源

    @Test
    fun accountStrings_haveSameKeysAndFormatsInEveryLocale() {
        val defaults = readStrings("values")
        assertEquals(13, defaults.size)
        locales.forEach { dir ->
            val localized = readStrings(dir)
            assertEquals("$dir keys differ", defaults.keys, localized.keys)
            defaults.forEach { (key, value) ->
                assertEquals("$dir format differs for $key", signature(value), signature(localized.getValue(key)))
                assertTrue("$dir shows key as copy: $key", localized.getValue(key).isNotBlank() && localized.getValue(key) != key)
            }
        }
        assertTrue(defaults.keys.all { it.startsWith("v4_acct_") })
        val declared = R.string::class.java.fields.map { it.name }.filter { it.startsWith("v4_acct_") }.toSet()
        assertEquals(defaults.keys, declared)
    }

    @Test
    fun accountStrings_simplifiedChineseIsFullyTranslated() {
        val zh = readStrings("values-zh-rCN")
        val untranslated = zh.filter { (_, value) ->
            val plain = formats.replace(value, "")
            !Regex("[\\u3400-\\u9fff]").containsMatchIn(plain) || Regex("[A-Za-z]").containsMatchIn(plain)
        }
        assertTrue("Untranslated zh-rCN: $untranslated", untranslated.isEmpty())
        assertEquals("最近有 3 次失败的登录尝试。如果不是你本人操作，建议立即修改密码。", String.format(zh.getValue("v4_acct_history_failed_note"), 3))
        assertEquals("关于 Chatly", String.format(zh.getValue("v4_acct_about_title"), "Chatly"))
    }

    // endregion

    private val locales = listOf("values-es", "values-zh-rCN", "values-zh-rTW", "values-ja", "values-de", "values-fr", "values-ru", "values-hi")
    private val formats = Regex("%(?:[1-9][0-9]*\\\$)?[sd]|%%")

    private fun signature(value: String): List<String> = formats.findAll(value).map { it.value }.sorted().toList()

    private fun readStrings(directory: String): Map<String, String> {
        val root = listOf(File("src/main/res"), File("app/src/main/res")).first { it.isDirectory }
        val factory = DocumentBuilderFactory.newInstance().apply {
            setFeature("http://apache.org/xml/features/disallow-doctype-decl", true)
        }
        val nodes = factory.newDocumentBuilder().parse(File(root, "$directory/strings_v4_account.xml")).getElementsByTagName("string")
        val values = linkedMapOf<String, String>()
        for (index in 0 until nodes.length) {
            val node = nodes.item(index)
            val key = node.attributes.getNamedItem("name").nodeValue
            assertTrue("Duplicate in $directory: $key", key !in values)
            values[key] = node.textContent
        }
        return values
    }

    private fun device(id: String, name: String = "Device $id", current: Boolean = false, platform: String = "android") =
        AuthDevice(deviceId = id, deviceName = name, platform = platform, isCurrent = current)

    private fun record(
        id: String,
        loginAt: String?,
        success: Boolean = true,
        failureReason: String? = null,
        deviceName: String? = null,
        platform: String? = null,
        city: String? = null,
    ) = LoginHistoryRecord(
        id = id,
        ipAddress = "10.0.0.1",
        loginMethod = "password",
        loginAt = loginAt,
        success = success,
        failureReason = failureReason,
        deviceName = deviceName,
        platform = platform,
        locationCity = city,
    )

    private fun e2ee(id: String, status: String) = E2eeDeviceInfo(id = id, deviceLabel = "Device $id", status = status)

    private fun update(mandatory: Boolean) =
        AppUpdateInfo(
            id = "v",
            version = "4.1.0",
            buildNumber = 41000,
            mandatory = mandatory,
            checksum = "abc",
            fileSize = 1024,
            downloadUrl = "https://example.invalid/a.apk",
            releaseNotes = null,
        )
}
