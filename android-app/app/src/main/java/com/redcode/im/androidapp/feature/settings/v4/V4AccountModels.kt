package com.redcode.im.androidapp.feature.settings.v4

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AuthDevice
import com.redcode.im.androidapp.core.model.LoginHistoryRecord
import com.redcode.im.androidapp.e2ee.E2eeDeviceInfo
import com.redcode.im.androidapp.feature.settings.E2eeDeviceManagementUiState
import com.redcode.im.androidapp.feature.settings.formatActivityTime
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.v4.V4IconTint
import com.redcode.im.androidapp.update.AppUpdateInfo
import com.redcode.im.androidapp.update.UpdateFailureReason
import com.redcode.im.androidapp.update.UpdateState
import java.time.Instant
import java.time.LocalDate
import java.time.OffsetDateTime
import java.time.ZoneId
import java.time.format.DateTimeFormatter
import java.time.format.FormatStyle
import java.util.Locale

// v4 账号与安全、登录设备 / 记录、加密设备、修改密码、注销、反馈、关于等设置子页的纯逻辑（011 T030）。
// 只做显示用的推导，不改 ViewModel 行为；文案以资源 ID + 参数返回，界面再解析，便于 JVM 单测。

/** 待解析的文案：资源 + 参数，或接口原样返回的文字（设备名、失败原因等）。 */
sealed interface V4AcctText {
    data class Res(@param:StringRes val res: Int, val args: List<Any> = emptyList()) : V4AcctText

    data class Raw(val text: String) : V4AcctText
}

internal fun v4AcctRes(@StringRes res: Int, vararg args: Any): V4AcctText = V4AcctText.Res(res, args.toList())

/** 列表页状态（原型 loading / 错误 / 空态 / 列表）：已有内容时始终显示内容，错误改为行内提示。 */
enum class V4AcctListPhase { Loading, Error, Empty, Content }

fun v4AcctListPhase(isLoading: Boolean, errorMessage: String?, isEmpty: Boolean): V4AcctListPhase =
    when {
        !isEmpty -> V4AcctListPhase.Content
        isLoading -> V4AcctListPhase.Loading
        !errorMessage.isNullOrBlank() -> V4AcctListPhase.Error
        else -> V4AcctListPhase.Empty
    }

// region 设备图标与名称

/** 设备图标（原型 `devIc`：手机 / 笔记本 / 显示器）。 */
@DrawableRes
fun v4AcctDeviceIcon(platform: String?): Int =
    when (platform?.lowercase()) {
        "android", "ios" -> R.drawable.v4_ic_smartphone
        "macos" -> R.drawable.v4_ic_laptop
        "windows", "linux" -> R.drawable.v4_ic_monitor
        "web" -> R.drawable.v4_ic_globe
        else -> R.drawable.v4_ic_devices
    }

fun v4AcctDeviceTint(platform: String?): V4IconTint =
    when (platform?.lowercase()) {
        "android" -> V4IconTint.Green
        "ios" -> V4IconTint.Blue
        "macos", "windows", "linux" -> V4IconTint.Indigo
        "web" -> V4IconTint.Teal
        else -> V4IconTint.Gray
    }

/** 平台名：系统名原样显示，Web / 未知走本地化文案。 */
fun v4AcctPlatformLabel(platform: String): V4AcctText =
    when (platform.lowercase()) {
        "android" -> V4AcctText.Raw("Android")
        "ios" -> V4AcctText.Raw("iOS")
        "windows" -> V4AcctText.Raw("Windows")
        "macos" -> V4AcctText.Raw("macOS")
        "linux" -> V4AcctText.Raw("Linux")
        "web" -> v4AcctRes(R.string.g2_platform_web)
        else -> if (platform.isBlank()) v4AcctRes(R.string.g2_platform_unknown) else V4AcctText.Raw(platform)
    }

/** 登录设备名：空或 "unknown" 显示“未知设备”。 */
fun v4AcctDeviceName(device: AuthDevice): V4AcctText {
    val name = device.deviceName.trim()
    return if (name.isEmpty() || name.equals("unknown", ignoreCase = true)) v4AcctRes(R.string.unknown_device_name) else V4AcctText.Raw(name)
}

/** 最近活跃：有时间按相对时间，否则“最近活跃”。 */
fun v4AcctDeviceActivity(lastSeenAt: String?): V4AcctText =
    lastSeenAt?.let { V4AcctText.Raw(formatActivityTime(it)) } ?: v4AcctRes(R.string.g2_recently_active)

/** 当前设备与其他设备（原型“当前设备”“其他设备 · N”），保持服务端顺序。 */
data class V4AcctDeviceSplit(val current: List<AuthDevice>, val others: List<AuthDevice>)

fun v4AcctSplitDevices(active: List<AuthDevice>): V4AcctDeviceSplit =
    V4AcctDeviceSplit(current = active.filter { it.isCurrent }, others = active.filterNot { it.isCurrent })

// endregion

// region 登录记录

data class V4AcctHistoryGroup(val key: String, val title: V4AcctText, val records: List<LoginHistoryRecord>)

internal fun v4AcctParseInstant(value: String?): Instant? =
    value?.let { raw -> runCatching { OffsetDateTime.parse(raw).toInstant() }.getOrNull() }

/**
 * 登录记录按天分组（原型 `HISTORY`：今天 / 昨天 / 日期），组内保持服务端顺序；时间缺失或无法解析的单独一组放最后。
 */
fun v4AcctHistoryGroups(
    records: List<LoginHistoryRecord>,
    now: Instant = Instant.now(),
    zone: ZoneId = ZoneId.systemDefault(),
    locale: Locale = Locale.getDefault(),
): List<V4AcctHistoryGroup> {
    val unknownKey = "unknown"
    val today = now.atZone(zone).toLocalDate()
    val buckets = linkedMapOf<String, Pair<V4AcctText, MutableList<LoginHistoryRecord>>>()
    records.forEach { record ->
        val day = v4AcctParseInstant(record.loginAt)?.atZone(zone)?.toLocalDate()
        val key = day?.toString() ?: unknownKey
        val bucket = buckets.getOrPut(key) {
            val title = if (day == null) v4AcctRes(R.string.g2_time_unknown) else v4AcctDayTitle(day, today, locale)
            title to mutableListOf()
        }
        bucket.second += record
    }
    val ordered = buckets.entries.sortedBy { it.key == unknownKey }
    return ordered.map { (key, value) -> V4AcctHistoryGroup(key, value.first, value.second.toList()) }
}

fun v4AcctDayTitle(day: LocalDate, today: LocalDate, locale: Locale = Locale.getDefault()): V4AcctText =
    when (day) {
        today -> v4AcctRes(R.string.today)
        today.minusDays(1) -> v4AcctRes(R.string.g2_yesterday)
        else -> V4AcctText.Raw(day.format(DateTimeFormatter.ofLocalizedDate(FormatStyle.MEDIUM).withLocale(locale)))
    }

/** 组内右侧时间（时:分）；时间缺失时“时间未知”。 */
fun v4AcctHistoryTime(record: LoginHistoryRecord, zone: ZoneId = ZoneId.systemDefault()): V4AcctText =
    v4AcctParseInstant(record.loginAt)
        ?.let { V4AcctText.Raw(it.atZone(zone).format(DateTimeFormatter.ofPattern("HH:mm"))) }
        ?: v4AcctRes(R.string.g2_time_unknown)

/** 失败的登录尝试数（原型顶部提示条）。 */
fun v4AcctHistoryFailureCount(records: List<LoginHistoryRecord>): Int = records.count { !it.success }

/** 结果标签：成功“登录成功”；失败用服务端原因，没有则“异常”。 */
fun v4AcctHistoryTag(record: LoginHistoryRecord): V4AcctText =
    when {
        record.success -> v4AcctRes(R.string.g2_login_success)
        !record.failureReason.isNullOrBlank() -> V4AcctText.Raw(record.failureReason.trim())
        else -> v4AcctRes(R.string.g2_abnormal)
    }

/** 记录标题：设备名，没有则按平台“Android 客户端”等。 */
fun v4AcctHistoryDeviceLabel(record: LoginHistoryRecord): V4AcctText {
    record.deviceName?.trim()?.takeIf { it.isNotEmpty() }?.let { return V4AcctText.Raw(it) }
    return when (record.platform?.lowercase()) {
        "android" -> v4AcctRes(R.string.g2_client_android)
        "ios" -> v4AcctRes(R.string.g2_client_ios)
        "web" -> v4AcctRes(R.string.g2_client_web)
        else -> v4AcctRes(R.string.unknown_device_name)
    }
}

/** 登录方式（与 v3 登录记录一致）。 */
fun v4AcctLoginMethod(method: String): V4AcctText =
    when (method.lowercase()) {
        "password" -> v4AcctRes(R.string.g2_method_password)
        "sms" -> v4AcctRes(R.string.g2_method_sms)
        "qr" -> v4AcctRes(R.string.g2_method_qr)
        "websocket" -> v4AcctRes(R.string.g2_method_session_restore)
        "refresh" -> v4AcctRes(R.string.g2_method_auto_refresh)
        else -> if (method.isBlank()) v4AcctRes(R.string.g2_method_unknown) else V4AcctText.Raw(method)
    }

/** 副标题左半：城市优先，否则 IP（右半拼登录方式）。 */
fun v4AcctHistoryLocation(record: LoginHistoryRecord): String =
    record.locationCity?.trim()?.takeIf { it.isNotEmpty() } ?: record.ipAddress

// endregion

// region 加密设备

const val V4AcctE2eePending = "pending_approval"
const val V4AcctE2eeActive = "active"
const val V4AcctE2eeRevoked = "revoked"

data class V4AcctE2eeSplit(val pending: List<E2eeDeviceInfo>, val others: List<E2eeDeviceInfo>)

/** 待批准单独一组；其余当前设备在前、已撤销放最后，同级保持原顺序。 */
fun v4AcctSplitE2ee(devices: List<E2eeDeviceInfo>, currentDeviceId: String?): V4AcctE2eeSplit {
    val pending = devices.filter { it.status == V4AcctE2eePending }
    val rank: (E2eeDeviceInfo) -> Int = { if (it.id == currentDeviceId) 0 else if (it.status == V4AcctE2eeRevoked) 2 else 1 }
    val others = devices.filter { it.status != V4AcctE2eePending }.sortedBy(rank)
    return V4AcctE2eeSplit(pending, others)
}

fun v4AcctE2eeStatus(status: String): V4AcctText =
    when (status) {
        V4AcctE2eePending -> v4AcctRes(R.string.pending_approval)
        V4AcctE2eeActive -> v4AcctRes(R.string.active)
        V4AcctE2eeRevoked -> v4AcctRes(R.string.revoked)
        else -> V4AcctText.Raw(status)
    }

enum class V4AcctE2eeAction { Approve, Revoke, None }

/** 行尾操作：待批准可批准；其他设备的活跃凭据可撤销；当前设备与已撤销的不提供操作（与 v3 一致）。 */
fun v4AcctE2eeAction(device: E2eeDeviceInfo, currentDeviceId: String?): V4AcctE2eeAction =
    when {
        device.status == V4AcctE2eePending -> V4AcctE2eeAction.Approve
        device.status == V4AcctE2eeActive && device.id != currentDeviceId -> V4AcctE2eeAction.Revoke
        else -> V4AcctE2eeAction.None
    }

fun v4AcctE2eeTint(status: String): V4IconTint =
    when (status) {
        V4AcctE2eePending -> V4IconTint.Orange
        V4AcctE2eeRevoked -> V4IconTint.Gray
        else -> V4IconTint.Green
    }

/** 账号与安全页“加密设备”行的副标题（与 v3 `e2eeDeviceSummary` 同口径）。 */
fun v4AcctE2eeSummary(state: E2eeDeviceManagementUiState): V4AcctText {
    val pending = state.devices.count { it.status == V4AcctE2eePending }
    return when {
        state.isLoading -> v4AcctRes(R.string.loading)
        state.errorMessage != null -> v4AcctRes(R.string.load_failed)
        pending > 0 -> v4AcctRes(R.string.pending_approvals, pending)
        else -> v4AcctRes(R.string.active_devices, state.devices.count { it.status == V4AcctE2eeActive })
    }
}

// endregion

// region 修改密码 / 反馈

enum class V4AcctPasswordField { Current, New, Confirm }

/**
 * 把 [com.redcode.im.androidapp.feature.settings.PasswordViewModel] 的单条错误放到对应输入框下：
 * 长度 / 组成 / 空格 / 与旧密码相同 → 新密码；两次不一致 → 确认密码；其他（服务端，如旧密码错误）→ 当前密码。
 */
fun v4AcctPasswordErrorField(message: String?): V4AcctPasswordField? {
    if (message.isNullOrBlank()) return null
    val newPasswordErrors = listOf(
        R.string.g2_new_password_too_short,
        R.string.g2_new_password_need_mix,
        R.string.g2_new_password_no_space,
        R.string.g2_new_password_same,
    ).map(AppText::string)
    return when (message) {
        in newPasswordErrors -> V4AcctPasswordField.New
        AppText.string(R.string.g2_new_password_mismatch) -> V4AcctPasswordField.Confirm
        else -> V4AcctPasswordField.Current
    }
}

/** 反馈字数（原型 `.st-count`）。 */
fun v4AcctCounter(length: Int, max: Int): String = "$length/$max"

const val V4AcctFeedbackMaxLength = 1000

// endregion

// region 关于 / 版本

/** 更新卡片中“新版本”部分的进度阶段。 */
sealed interface V4AcctUpdateStage {
    data object Idle : V4AcctUpdateStage

    data class Downloading(val percent: Int?) : V4AcctUpdateStage

    data class Ready(val awaitingPermission: Boolean) : V4AcctUpdateStage

    data object Installing : V4AcctUpdateStage

    data class Failed(val reason: UpdateFailureReason) : V4AcctUpdateStage
}

/** 关于页更新卡片（原型 `about`：检查中 / 检查失败 / 已是最新 / 发现新版本）。 */
sealed interface V4AcctUpdatePhase {
    data object Checking : V4AcctUpdatePhase

    data class CheckFailed(val reason: UpdateFailureReason) : V4AcctUpdatePhase

    data object UpToDate : V4AcctUpdatePhase

    data class Available(val info: AppUpdateInfo, val stage: V4AcctUpdateStage) : V4AcctUpdatePhase {
        val forced: Boolean get() = info.mandatory
    }
}

fun v4AcctUpdatePhase(state: UpdateState): V4AcctUpdatePhase =
    when (state) {
        UpdateState.Idle, is UpdateState.Checking -> V4AcctUpdatePhase.Checking
        UpdateState.UpToDate -> V4AcctUpdatePhase.UpToDate
        is UpdateState.Available -> V4AcctUpdatePhase.Available(state.info, V4AcctUpdateStage.Idle)
        is UpdateState.Downloading -> V4AcctUpdatePhase.Available(state.info, V4AcctUpdateStage.Downloading(v4AcctPercent(state.fraction)))
        is UpdateState.Ready -> V4AcctUpdatePhase.Available(state.info, V4AcctUpdateStage.Ready(state.awaitingInstallPermission))
        is UpdateState.Installing -> V4AcctUpdatePhase.Available(state.info, V4AcctUpdateStage.Installing)
        is UpdateState.Failed ->
            state.info?.let { V4AcctUpdatePhase.Available(it, V4AcctUpdateStage.Failed(state.reason)) }
                ?: V4AcctUpdatePhase.CheckFailed(state.reason)
    }

/** 0..1 → 0..100；未知总大小返回 null（不定进度）。 */
fun v4AcctPercent(fraction: Float?): Int? = fraction?.let { (it.coerceIn(0f, 1f) * 100).toInt() }

/** 安装包大小（原型“86.4 MB”）；未知或非正数返回 null。 */
fun v4AcctFileSize(bytes: Long?): String? {
    if (bytes == null || bytes <= 0) return null
    val mb = bytes / (1024.0 * 1024.0)
    return if (mb >= 1) String.format(Locale.ROOT, "%.1f MB", mb) else String.format(Locale.ROOT, "%.0f KB", bytes / 1024.0)
}

// endregion
