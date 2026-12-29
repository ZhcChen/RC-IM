package com.redcode.im.androidapp.feature.permissions

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.provider.Settings
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import androidx.core.app.ActivityCompat
import androidx.core.app.NotificationManagerCompat
import androidx.core.content.ContextCompat
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner

data class NotificationPermissionAccessState(
    val notificationsAllowed: Boolean,
    val requestInFlight: Boolean = false,
    val opensSettings: Boolean = false,
    val completionCount: Int = 0,
)

data class NotificationPermissionAccess(
    val state: NotificationPermissionAccessState,
    val requestOrOpenSettings: () -> Unit,
)

internal enum class NotificationPermissionAction { None, RequestRuntimePermission, OpenSettings }

internal fun notificationPermissionAction(
    sdk: Int,
    runtimeGranted: Boolean,
    notificationsEnabled: Boolean,
    requestedBefore: Boolean,
    shouldShowRationale: Boolean,
    requestInFlight: Boolean,
): NotificationPermissionAction = when {
    requestInFlight -> NotificationPermissionAction.None
    notificationsEnabled && (sdk < 33 || runtimeGranted) -> NotificationPermissionAction.OpenSettings
    sdk >= 33 && !runtimeGranted && !requestedBefore && !shouldShowRationale -> NotificationPermissionAction.RequestRuntimePermission
    else -> NotificationPermissionAction.OpenSettings
}

@Composable
fun rememberNotificationPermissionAccess(): NotificationPermissionAccess {
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    val preferences = remember(context) { context.applicationContext.getSharedPreferences("notification_permission_access", Context.MODE_PRIVATE) }
    var runtimeRequestInFlight by rememberSaveable { mutableStateOf(false) }
    var settingsInFlight by rememberSaveable { mutableStateOf(false) }
    var completionCount by rememberSaveable { mutableStateOf(0) }
    var allowed by remember(context) { mutableStateOf(context.notificationsAllowed()) }
    var opensSettings by remember(context) { mutableStateOf(context.opensNotificationSettings(preferences.getBoolean("requested", false))) }
    val launcher = rememberLauncherForActivityResult(ActivityResultContracts.RequestPermission()) {
        preferences.edit().putBoolean("requested", true).apply()
        runtimeRequestInFlight = false
        allowed = context.notificationsAllowed()
        opensSettings = context.opensNotificationSettings(requestedBefore = true)
        completionCount += 1
    }

    DisposableEffect(lifecycleOwner, context) {
        val observer = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                allowed = context.notificationsAllowed()
                opensSettings = context.opensNotificationSettings(preferences.getBoolean("requested", false))
                if (settingsInFlight) {
                    settingsInFlight = false
                    completionCount += 1
                }
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    return NotificationPermissionAccess(
        state = NotificationPermissionAccessState(allowed, runtimeRequestInFlight || settingsInFlight, opensSettings, completionCount),
        requestOrOpenSettings = {
            val activity = context.notificationActivity()
            val runtimeGranted = context.notificationRuntimeGranted()
            val notificationsEnabled = NotificationManagerCompat.from(context).areNotificationsEnabled()
            allowed = notificationsEnabled && runtimeGranted
            opensSettings = context.opensNotificationSettings(preferences.getBoolean("requested", false))
            val action = notificationPermissionAction(
                sdk = Build.VERSION.SDK_INT,
                runtimeGranted = runtimeGranted,
                notificationsEnabled = notificationsEnabled,
                requestedBefore = preferences.getBoolean("requested", false),
                shouldShowRationale = Build.VERSION.SDK_INT >= 33 && activity != null &&
                    ActivityCompat.shouldShowRequestPermissionRationale(activity, Manifest.permission.POST_NOTIFICATIONS),
                requestInFlight = runtimeRequestInFlight || settingsInFlight,
            )
            when (action) {
                NotificationPermissionAction.None -> Unit
                NotificationPermissionAction.RequestRuntimePermission -> {
                    // Persist before launching: a process restart must not restart the permission loop.
                    preferences.edit().putBoolean("requested", true).apply()
                    opensSettings = true
                    runtimeRequestInFlight = true
                    try {
                        launcher.launch(Manifest.permission.POST_NOTIFICATIONS)
                    } catch (_: RuntimeException) {
                        runtimeRequestInFlight = false
                        settingsInFlight = context.openNotificationSettings()
                        if (!settingsInFlight) completionCount += 1
                    }
                }
                NotificationPermissionAction.OpenSettings -> {
                    settingsInFlight = context.openNotificationSettings()
                    if (!settingsInFlight) completionCount += 1
                }
            }
        },
    )
}

private fun Context.notificationRuntimeGranted(): Boolean =
    Build.VERSION.SDK_INT < 33 || ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED

private fun Context.opensNotificationSettings(requestedBefore: Boolean): Boolean {
    val activity = notificationActivity()
    return notificationPermissionAction(
        sdk = Build.VERSION.SDK_INT,
        runtimeGranted = notificationRuntimeGranted(),
        notificationsEnabled = NotificationManagerCompat.from(this).areNotificationsEnabled(),
        requestedBefore = requestedBefore,
        shouldShowRationale = Build.VERSION.SDK_INT >= 33 && activity != null &&
            ActivityCompat.shouldShowRequestPermissionRationale(activity, Manifest.permission.POST_NOTIFICATIONS),
        requestInFlight = false,
    ) == NotificationPermissionAction.OpenSettings
}

private fun Context.notificationsAllowed(): Boolean =
    notificationRuntimeGranted() && NotificationManagerCompat.from(this).areNotificationsEnabled()

private fun Context.notificationActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> if (baseContext === this) null else baseContext.notificationActivity()
    else -> null
}

private fun Context.openNotificationSettings(): Boolean {
    val details = Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.parse("package:$packageName"))
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    val notificationSettings = if (Build.VERSION.SDK_INT >= 26) {
        Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
            .putExtra(Settings.EXTRA_APP_PACKAGE, packageName)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
    } else details
    return try {
        startActivity(notificationSettings)
        true
    } catch (_: RuntimeException) {
        try {
            startActivity(details)
            true
        } catch (_: RuntimeException) {
            false
        }
    }
}
