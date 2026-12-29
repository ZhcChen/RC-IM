package com.redcode.im.androidapp.feature.permissions

import androidx.annotation.StringRes
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.AppText

enum class RuntimePermissionKind(
    @StringRes private val recoverableMessage: Int,
    @StringRes private val permanentlyDeniedMessage: Int,
) {
    Notifications(
        recoverableMessage = R.string.g1_perm_notifications_denied,
        permanentlyDeniedMessage = R.string.g1_perm_notifications_blocked,
    ),
    Microphone(
        recoverableMessage = R.string.g1_perm_microphone_denied,
        permanentlyDeniedMessage = R.string.g1_perm_microphone_blocked,
    ),
    ;

    fun prompt(permanentlyDenied: Boolean): PermissionRecoveryPrompt =
        PermissionRecoveryPrompt(
            message = AppText.string(if (permanentlyDenied) permanentlyDeniedMessage else recoverableMessage),
            actionLabel = if (permanentlyDenied) AppText.string(R.string.g1_perm_open_settings) else AppText.string(R.string.g1_perm_grant_again),
            opensAppSettings = permanentlyDenied,
        )
}

data class PermissionRecoveryPrompt(
    val message: String,
    val actionLabel: String,
    val opensAppSettings: Boolean,
)

data class PermissionRecoveryState(
    val deniedCount: Int = 0,
    val prompt: PermissionRecoveryPrompt? = null,
) {
    fun onGranted(): PermissionRecoveryState = PermissionRecoveryState()

    fun onDenied(
        kind: RuntimePermissionKind,
        shouldShowRationale: Boolean,
    ): PermissionRecoveryState {
        val nextDeniedCount = deniedCount + 1
        val permanentlyDenied = nextDeniedCount >= 2 || !shouldShowRationale
        return copy(
            deniedCount = nextDeniedCount,
            prompt = kind.prompt(permanentlyDenied),
        )
    }

    fun dismissPrompt(): PermissionRecoveryState = copy(prompt = null)
}
