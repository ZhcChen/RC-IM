package com.redcode.im.androidapp.feature.system

import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.feature.auth.AuthErrorKind
import com.redcode.im.androidapp.feature.auth.authFailureMessage
import com.redcode.im.androidapp.feature.discover.ScanPhase
import com.redcode.im.androidapp.feature.discover.ScanVisualState
import com.redcode.im.androidapp.feature.discover.scanLineAlpha
import com.redcode.im.androidapp.feature.discover.scanVisualState
import com.redcode.im.androidapp.feature.network.networkDiagnosticRows
import com.redcode.im.androidapp.network.ClientUpgradeRequiredException
import com.redcode.im.androidapp.network.NetworkDiagnosticEvent
import com.redcode.im.androidapp.network.NetworkFailure
import com.redcode.im.androidapp.network.NetworkFailureCause
import com.redcode.im.androidapp.ui.v4.V4ContentPhase
import java.io.IOException
import java.net.SocketTimeoutException
import java.util.Locale
import java.util.TimeZone
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** 011 T031 系统页纯逻辑：权限引导、手机号提示、区号、登录错误分类、空 / 错 / 加载态、扫码外框、网络诊断。 */
class V4SystemModelsTest {
    // ---- 权限 ----

    @Test
    fun permissionState_mapsAndroidRuntimeResult() {
        assertEquals(V4PermissionState.Granted, v4PermissionState(granted = true, requestedBefore = true, canAskAgain = false))
        assertEquals(V4PermissionState.NotDetermined, v4PermissionState(granted = false, requestedBefore = false, canAskAgain = false))
        // 拒绝过一次、系统仍允许再弹（rationale = true）：还能直接请求。
        assertEquals(V4PermissionState.NotDetermined, v4PermissionState(granted = false, requestedBefore = true, canAskAgain = true))
        // 请求过且系统不再弹框：只能去系统设置。
        assertEquals(V4PermissionState.Denied, v4PermissionState(granted = false, requestedBefore = true, canAskAgain = false))
    }

    @Test
    fun permissionGuide_grantedHasNoGuide_otherStatesHaveThreeStepsAndMatchingAction() {
        V4PermissionKind.entries.forEach { kind ->
            assertNull(V4PermissionGuide.make(kind, V4PermissionState.Granted))
            val request = V4PermissionGuide.make(kind, V4PermissionState.NotDetermined)!!
            assertFalse(request.blocked)
            assertEquals(V4PermissionAction.Request, request.action)
            assertEquals(R.string.v4_perm_enable, request.actionLabel)
            assertEquals(listOf(R.string.v4_perm_step_request_1, R.string.v4_perm_step_request_2, R.string.v4_perm_step_request_3), request.steps)
            val blocked = V4PermissionGuide.make(kind, V4PermissionState.Denied)!!
            assertTrue(blocked.blocked)
            assertEquals(V4PermissionAction.OpenSettings, blocked.action)
            assertEquals(R.string.v4_perm_open_settings, blocked.actionLabel)
            assertEquals(3, blocked.steps.size)
            assertEquals(R.string.v4_perm_step_settings_1, blocked.steps.first())
            assertEquals(kind.texts().settingsStep, blocked.steps[1])
            assertTrue(request.title != blocked.title && request.body != blocked.body)
        }
    }

    @Test
    fun permissionTexts_eachKindHasDistinctCopy() {
        val titles = V4PermissionKind.entries.map { it.texts().title }
        assertEquals(titles.size, titles.toSet().size)
        assertEquals(R.string.v4_perm_notification_title, V4PermissionKind.Notification.texts().title)
        assertEquals(R.string.v4_perm_camera_blocked_body, V4PermissionKind.Camera.texts().blockedBody)
        assertEquals(R.string.v4_perm_microphone_settings_step, V4PermissionKind.Microphone.texts().settingsStep)
        assertEquals(R.drawable.v4_ic_mic, V4PermissionKind.Microphone.icon)
    }

    // ---- 手机号提示 / 区号 ----

    @Test
    fun phoneHint_localOnly_remaining_savedAs() {
        val rule = AccountPhoneRule(countryCode = "52", localLength = 10)
        assertEquals(V4PhoneHint.LocalOnly(10), V4PhoneHint.of("", rule))
        assertEquals(V4PhoneHint.Remaining(6), V4PhoneHint.of("5512", rule))
        assertEquals(V4PhoneHint.SavedAs("525512340000"), V4PhoneHint.of("5512340000", rule))
    }

    @Test
    fun authCountry_flagAndLocalizedName_unknownCodeHidden() {
        assertEquals("🇲🇽", V4AuthCountry.flag("MX"))
        assertEquals("🇲🇽 México", V4AuthCountry.name("52", Locale.forLanguageTag("es")))
        assertEquals("🇺🇸 United States", V4AuthCountry.name("1", Locale.ENGLISH))
        assertNull(V4AuthCountry.name("999", Locale.ENGLISH))
        assertTrue(V4AuthCountry.regionByDialCode.values.all { it.length == 2 })
    }

    // ---- 登录错误分类 ----

    @Test
    fun authErrorKind_classifiesRequestFailures() {
        assertEquals(AuthErrorKind.Credentials, AuthErrorKind.classify(NetworkFailure(statusCode = 401, message = "账号或密码错误", code = 40004)))
        assertEquals(AuthErrorKind.Network(timeout = false), AuthErrorKind.classify(IOException("Failed to connect")))
        assertEquals(AuthErrorKind.Network(timeout = true), AuthErrorKind.classify(SocketTimeoutException("timeout")))
        assertEquals(AuthErrorKind.Network(timeout = false), AuthErrorKind.classify(NetworkFailure(message = "x", cause = IOException("reset"))))
        assertEquals(AuthErrorKind.UpgradeRequired, AuthErrorKind.classify(ClientUpgradeRequiredException(message = "old")))
        assertEquals(AuthErrorKind.UpgradeRequired, AuthErrorKind.classify(RuntimeException(ClientUpgradeRequiredException(statusCode = 400, message = "old"))))
        assertEquals(AuthErrorKind.Other, AuthErrorKind.classify(NetworkFailure(statusCode = 500, message = "oops")))
        assertEquals(AuthErrorKind.Other, AuthErrorKind.classify(NetworkFailure(statusCode = 403, message = "forbidden")))
        assertEquals(AuthErrorKind.Other, AuthErrorKind.classify(IllegalArgumentException("当前已关闭邮箱登录，请使用普通账号")))
    }

    @Test
    fun authFailureMessage_mapsByKind() {
        assertEquals("账号或密码错误", authFailureMessage(AuthErrorKind.Credentials, NetworkFailure(statusCode = 401, message = "Unauthorized")))
        assertTrue(authFailureMessage(AuthErrorKind.Network(timeout = false), IOException("x")).isNotBlank())
        assertTrue(
            authFailureMessage(AuthErrorKind.Network(timeout = true), SocketTimeoutException("x")) !=
                authFailureMessage(AuthErrorKind.Network(timeout = false), IOException("x")),
        )
        assertEquals("当前已关闭邮箱登录，请使用普通账号", authFailureMessage(AuthErrorKind.Other, IllegalArgumentException("当前已关闭邮箱登录，请使用普通账号")))
        assertTrue(authFailureMessage(AuthErrorKind.Other, IllegalStateException()).isNotBlank())
        assertTrue(authFailureMessage(AuthErrorKind.UpgradeRequired, ClientUpgradeRequiredException(message = "old")).isNotBlank())
    }

    // ---- 空 / 错 / 加载态 ----

    @Test
    fun contentPhase_resolve() {
        assertEquals(V4ContentPhase.Loading, V4ContentPhase.resolve(isLoading = false, hasLoaded = false, errorMessage = null, isEmpty = true))
        assertEquals(V4ContentPhase.Loading, V4ContentPhase.resolve(isLoading = true, hasLoaded = true, errorMessage = "x", isEmpty = true))
        assertEquals(V4ContentPhase.Error("断网"), V4ContentPhase.resolve(isLoading = false, hasLoaded = true, errorMessage = "断网", isEmpty = true))
        assertEquals(V4ContentPhase.Error("断网"), V4ContentPhase.resolve(isLoading = false, hasLoaded = false, errorMessage = "断网", isEmpty = true))
        assertEquals(V4ContentPhase.Empty, V4ContentPhase.resolve(isLoading = false, hasLoaded = true, errorMessage = " ", isEmpty = true))
        // 有内容时刷新失败 / 正在刷新都保持内容。
        assertEquals(V4ContentPhase.Content, V4ContentPhase.resolve(isLoading = true, hasLoaded = true, errorMessage = "x", isEmpty = false))
    }

    // ---- 扫码外框 ----

    @Test
    fun scanVisualState_priorities() {
        assertEquals(ScanVisualState.Scanning, scanVisualState(true, ScanPhase.Scanning, isRecognizing = false, hasResultTarget = false))
        assertEquals(ScanVisualState.Recognizing, scanVisualState(true, ScanPhase.Scanning, isRecognizing = true, hasResultTarget = false))
        assertEquals(ScanVisualState.Recognizing, scanVisualState(true, ScanPhase.Recognized, isRecognizing = false, hasResultTarget = true))
        assertEquals(ScanVisualState.LoginRecognized, scanVisualState(true, ScanPhase.Recognized, isRecognizing = false, hasResultTarget = false))
        // 相册识别出登录码时即使相机未授权也显示确认卡片。
        assertEquals(ScanVisualState.LoginRecognized, scanVisualState(false, ScanPhase.Recognized, isRecognizing = false, hasResultTarget = false))
        assertEquals(ScanVisualState.CameraDenied, scanVisualState(false, ScanPhase.NotRecognized, isRecognizing = false, hasResultTarget = false))
        assertEquals(ScanVisualState.NotRecognized, scanVisualState(true, ScanPhase.NotRecognized, isRecognizing = false, hasResultTarget = false))
        assertTrue(ScanVisualState.NotRecognized.frozen && !ScanVisualState.NotRecognized.showFrame)
        assertTrue(ScanVisualState.Scanning.showFrame && !ScanVisualState.Scanning.frozen)
        assertFalse(ScanVisualState.CameraDenied.showFrame)
    }

    @Test
    fun scanLineAlpha_fadesAtEnds() {
        assertEquals(0f, scanLineAlpha(0f), 0.001f)
        assertEquals(0.5f, scanLineAlpha(0.06f), 0.001f)
        assertEquals(1f, scanLineAlpha(0.5f), 0.001f)
        assertEquals(0.5f, scanLineAlpha(0.94f), 0.001f)
        assertEquals(0f, scanLineAlpha(1.2f), 0.001f)
    }

    // ---- 网络诊断 ----

    @Test
    fun networkDiagnosticRows_newestFirst_limited_formatted() {
        val events =
            (1..25).map { i ->
                NetworkDiagnosticEvent(
                    timeMillis = i * 1000L,
                    method = "GET",
                    host = "api.example",
                    path = "/p$i",
                    durationMs = 10L * i,
                    statusCode = if (i == 25) null else 200,
                    cause = if (i == 25) NetworkFailureCause.Timeout else null,
                )
            }
        val rows = networkDiagnosticRows(events, limit = 20, timeZone = TimeZone.getTimeZone("UTC"))
        assertEquals(20, rows.size)
        assertEquals("GET api.example/p25", rows.first().title)
        assertFalse(rows.first().ok)
        assertEquals("Timeout · 250 ms · 00:00:25", rows.first().detail)
        assertEquals("200 · 240 ms · 00:00:24", rows[1].detail)
        assertTrue(rows[1].ok)
        assertTrue(networkDiagnosticRows(emptyList()).isEmpty())
    }
}
