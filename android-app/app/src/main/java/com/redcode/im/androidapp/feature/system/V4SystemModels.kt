package com.redcode.im.androidapp.feature.system

import androidx.annotation.DrawableRes
import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.core.model.AccountPhoneRule
import com.redcode.im.androidapp.feature.auth.composePhoneAccountName
import com.redcode.im.androidapp.feature.auth.isPhoneLocalNumberComplete
import java.util.Locale

/*
 * v4 系统页（011 T031）的纯逻辑：权限引导内容、手机号输入提示、区号 → 国家 / 地区。
 * 口径同 iOS `V4SystemModels.swift`。
 */

/** 需要引导的运行时权限。Android 选图 / 存图走系统选择器与 MediaStore，没有相册 / 存储运行时权限，故不含相册。 */
enum class V4PermissionKind(@param:DrawableRes val icon: Int) {
    Notification(R.drawable.v4_ic_bell),
    Camera(R.drawable.v4_ic_camera),
    Microphone(R.drawable.v4_ic_mic),
}

/** 权限状态：未请求过（可弹系统框）/ 已被拒绝且系统不再弹框（只能去系统设置）/ 已允许。 */
enum class V4PermissionState { NotDetermined, Denied, Granted }

/**
 * Android 运行时权限 → v4 状态。
 * - 已授权 → Granted；
 * - 从未请求过，或系统仍允许再弹一次（`shouldShowRequestPermissionRationale` 为 true）→ NotDetermined；
 * - 请求过且系统不再弹框（“不再询问” / 两次拒绝 / 通知在系统层关闭）→ Denied。
 */
fun v4PermissionState(granted: Boolean, requestedBefore: Boolean, canAskAgain: Boolean): V4PermissionState =
    when {
        granted -> V4PermissionState.Granted
        !requestedBefore || canAskAgain -> V4PermissionState.NotDetermined
        else -> V4PermissionState.Denied
    }

enum class V4PermissionAction { Request, OpenSettings }

/** 权限引导页内容（原型 `perm/notify[/blocked]`；相机 / 麦克风按同一版式）。 */
data class V4PermissionGuide(
    val kind: V4PermissionKind,
    val blocked: Boolean,
    @param:StringRes val title: Int,
    @param:StringRes val body: Int,
    val steps: List<Int>,
    val action: V4PermissionAction,
    @param:StringRes val actionLabel: Int,
) {
    companion object {
        fun make(kind: V4PermissionKind, state: V4PermissionState): V4PermissionGuide? =
            when (state) {
                V4PermissionState.Granted -> null
                V4PermissionState.NotDetermined ->
                    V4PermissionGuide(
                        kind = kind,
                        blocked = false,
                        title = kind.texts().title,
                        body = kind.texts().body,
                        steps = listOf(R.string.v4_perm_step_request_1, R.string.v4_perm_step_request_2, R.string.v4_perm_step_request_3),
                        action = V4PermissionAction.Request,
                        actionLabel = R.string.v4_perm_enable,
                    )
                V4PermissionState.Denied ->
                    V4PermissionGuide(
                        kind = kind,
                        blocked = true,
                        title = kind.texts().blockedTitle,
                        body = kind.texts().blockedBody,
                        steps = listOf(R.string.v4_perm_step_settings_1, kind.texts().settingsStep, R.string.v4_perm_step_settings_3),
                        action = V4PermissionAction.OpenSettings,
                        actionLabel = R.string.v4_perm_open_settings,
                    )
            }
    }
}

/** 每种权限的文案键。 */
data class V4PermissionCopy(
    @param:StringRes val title: Int,
    @param:StringRes val body: Int,
    @param:StringRes val blockedTitle: Int,
    @param:StringRes val blockedBody: Int,
    @param:StringRes val settingsStep: Int,
)

fun V4PermissionKind.texts(): V4PermissionCopy =
    when (this) {
        V4PermissionKind.Notification ->
            V4PermissionCopy(
                R.string.v4_perm_notification_title,
                R.string.v4_perm_notification_body,
                R.string.v4_perm_notification_blocked_title,
                R.string.v4_perm_notification_blocked_body,
                R.string.v4_perm_notification_settings_step,
            )
        V4PermissionKind.Camera ->
            V4PermissionCopy(
                R.string.v4_perm_camera_title,
                R.string.v4_perm_camera_body,
                R.string.v4_perm_camera_blocked_title,
                R.string.v4_perm_camera_blocked_body,
                R.string.v4_perm_camera_settings_step,
            )
        V4PermissionKind.Microphone ->
            V4PermissionCopy(
                R.string.v4_perm_microphone_title,
                R.string.v4_perm_microphone_body,
                R.string.v4_perm_microphone_blocked_title,
                R.string.v4_perm_microphone_blocked_body,
                R.string.v4_perm_microphone_settings_step,
            )
    }

/** 手机号输入框下方的提示（原型 `phoneHint`）：未输入 → 只需填本地号码；未满 → 还差几位；已满 → 保存后的登录名。 */
sealed interface V4PhoneHint {
    data class LocalOnly(val length: Int) : V4PhoneHint

    data class Remaining(val count: Int) : V4PhoneHint

    data class SavedAs(val accountName: String) : V4PhoneHint

    companion object {
        fun of(localNumber: String, rule: AccountPhoneRule): V4PhoneHint =
            when {
                localNumber.isEmpty() -> LocalOnly(rule.localLength)
                isPhoneLocalNumberComplete(localNumber, rule) -> SavedAs(composePhoneAccountName(localNumber, rule))
                else -> Remaining((rule.localLength - localNumber.length).coerceAtLeast(0))
            }
    }
}

/** 区号 → 国家 / 地区（国旗 + 地区名）；后台规则只下发区号，这里只收常见区号，未收录的不显示该行。 */
object V4AuthCountry {
    val regionByDialCode: Map<String, String> =
        mapOf(
            "52" to "MX", "1" to "US", "34" to "ES", "57" to "CO", "54" to "AR", "56" to "CL", "51" to "PE", "58" to "VE",
            "593" to "EC", "502" to "GT", "503" to "SV", "504" to "HN", "505" to "NI", "506" to "CR", "507" to "PA",
            "591" to "BO", "595" to "PY", "598" to "UY", "53" to "CU", "55" to "BR", "44" to "GB", "49" to "DE", "33" to "FR",
            "7" to "RU", "91" to "IN", "81" to "JP", "86" to "CN",
        )

    /** “🇲🇽 México”（地区名按 [locale] 本地化）；未收录区号返回 null。 */
    fun name(dialCode: String, locale: Locale): String? {
        val region = regionByDialCode[dialCode] ?: return null
        val localized = Locale("", region).getDisplayCountry(locale).ifBlank { region }
        return "${flag(region)} $localized"
    }

    /** 两位地区码 → 区域指示符号组成的国旗 emoji。 */
    fun flag(region: String): String =
        region.uppercase(Locale.ROOT).filter { it in 'A'..'Z' }.map { Character.toChars(0x1F1E6 + (it - 'A')).concatToString() }.joinToString("")
}
