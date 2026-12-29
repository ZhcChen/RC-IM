package com.redcode.im.androidapp.update

import androidx.activity.compose.BackHandler
import androidx.annotation.StringRes
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.slideInVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.blur
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import androidx.lifecycle.repeatOnLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.settings.v4.V4AcctProgress
import com.redcode.im.androidapp.feature.system.V4SysAlert
import com.redcode.im.androidapp.feature.system.V4SysAlertButton
import com.redcode.im.androidapp.feature.system.V4SysBullet
import com.redcode.im.androidapp.feature.system.V4SysErrorBanner
import com.redcode.im.androidapp.feature.system.V4SysPrimaryButton
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass

@StringRes
internal fun updateFailureMessageRes(reason: UpdateFailureReason): Int =
    when (reason) {
        UpdateFailureReason.Network -> R.string.update_failure_network
        UpdateFailureReason.NoPackage -> R.string.update_failure_no_package
        UpdateFailureReason.MissingChecksum -> R.string.update_failure_missing_checksum
        UpdateFailureReason.SizeMismatch -> R.string.update_failure_size_mismatch
        UpdateFailureReason.ChecksumMismatch -> R.string.update_failure_checksum_mismatch
        UpdateFailureReason.Storage -> R.string.update_failure_storage
        UpdateFailureReason.InstallPermissionDenied -> R.string.update_failure_install_permission
        UpdateFailureReason.InstallFailed -> R.string.update_failure_install_failed
        UpdateFailureReason.StoreUnavailable -> R.string.update_failure_store_unavailable
    }

/**
 * 在应用最外层挂载更新体验：生命周期钩子（前台调度检查、回前台续装）、可选更新弹窗、强制更新阻断页
 * （011 T031，原型 `update/optional`、`update[/downloading|ready|error]`）。放在登录页和主界面之上，
 * 所以强制更新对两者都生效；判定见 [UpdateGate]（426 / 42601 立即强制，`mandatory` 强制）。
 * Google Play 渠道包（[UpdateDistribution.Play]）不下载 APK：两种界面的主按钮都改为“前往 Google Play 更新”。
 */
@Composable
fun UpdateHost(
    controller: UpdateController,
    modifier: Modifier = Modifier,
    content: @Composable () -> Unit,
) {
    val state by controller.state.collectAsStateWithLifecycle()
    val dismissed by controller.dismissedBuild.collectAsStateWithLifecycle()
    val serverRequiresUpgrade by controller.serverRequiresUpgrade.collectAsStateWithLifecycle()
    val lifecycleOwner = LocalLifecycleOwner.current

    DisposableEffect(lifecycleOwner, controller) {
        val observer =
            LifecycleEventObserver { _, event ->
                if (event == Lifecycle.Event.ON_RESUME) controller.onForeground()
            }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }
    LaunchedEffect(lifecycleOwner, controller) {
        lifecycleOwner.lifecycle.repeatOnLifecycle(Lifecycle.State.STARTED) {
            UpdateScheduler(controller).run()
        }
    }

    val gate = UpdateGate.evaluate(state, serverRequiresUpgrade, dismissed)
    val storeDistribution = !controller.distribution.selfUpdates
    Box(modifier.fillMaxSize()) {
        Box(Modifier.fillMaxSize().then(if (gate is UpdateGate.Forced) Modifier.blur(3.dp) else Modifier)) {
            content()
        }
        when (gate) {
            is UpdateGate.Optional ->
                OptionalUpdateDialog(
                    state = state,
                    info = gate.info,
                    onUpdate = controller::requestDownload,
                    onInstall = controller::requestInstall,
                    onRetry = controller::requestRetry,
                    onLater = controller::dismiss,
                    storeDistribution = storeDistribution,
                )
            is UpdateGate.Forced ->
                ForcedUpdateOverlay(
                    state = state,
                    info = gate.info,
                    currentVersion = controller.currentVersion,
                    onUpdate = controller::requestDownload,
                    onInstall = controller::requestInstall,
                    onRetry = controller::requestRetry,
                    onCheck = controller::requestCheck,
                    storeDistribution = storeDistribution,
                )
            UpdateGate.None -> Unit
        }
    }
}

/** 可选更新（原型 `update/optional`）：居中玻璃弹窗，图标 + “发现新版本 x” + 说明 + 更新内容，“稍后 / 更新”。 */
@Composable
internal fun BoxScope.OptionalUpdateDialog(
    state: UpdateState,
    info: AppUpdateInfo,
    onUpdate: () -> Unit,
    onInstall: () -> Unit,
    onRetry: () -> Unit,
    onLater: () -> Unit,
    /** 商店渠道：“更新”跳转商店，不出现下载/安装文案。 */
    storeDistribution: Boolean = false,
) {
    val colors = V4Theme.colors
    val notes = releaseNoteLines(info.releaseNotes)
    V4SysAlert(
        visible = true,
        title = appString(R.string.new_version_found, info.version),
        icon = R.drawable.v4_ic_sparkle,
        text = appString(R.string.optional_update_description),
        onDismiss = onLater,
        width = 310.dp,
        modifier = Modifier.testTag("update-banner"),
        body = {
            if (notes.isNotEmpty()) {
                Column(Modifier.fillMaxWidth().padding(top = 10.dp).heightIn(max = 180.dp).verticalScroll(rememberScrollState())) {
                    notes.forEach { V4SysBullet(it) }
                }
            }
            when (state) {
                is UpdateState.Downloading -> {
                    Column(Modifier.fillMaxWidth().padding(top = 14.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        V4AcctProgress(state.percent, Modifier.testTag("update-banner-progress"))
                        Text(
                            state.percent?.let { appString(R.string.v4_update_downloading_progress, it) } ?: appString(R.string.downloading_update),
                            style = V4Theme.typography.xs,
                            color = colors.textSecondary,
                        )
                    }
                }
                is UpdateState.Ready -> {
                    VerifiedLine(Modifier.padding(top = 12.dp))
                    if (state.awaitingInstallPermission) Caption(appString(R.string.update_awaiting_permission))
                }
                is UpdateState.Failed -> Caption(appString(updateFailureMessageRes(state.reason)), danger = true, tag = "update-banner-error")
                else -> Unit
            }
        },
    ) {
        V4SysAlertButton(appString(R.string.update_action_later), onLater, Modifier.weight(1f), tag = "update-banner-later")
        val (label, action) =
            when (state) {
                is UpdateState.Ready -> appString(R.string.update_action_install) to onInstall
                is UpdateState.Failed -> appString(R.string.update_action_retry) to onRetry
                is UpdateState.Downloading -> appString(R.string.downloading) to {}
                is UpdateState.Installing -> appString(R.string.update_installing) to {}
                else -> appString(if (storeDistribution) R.string.update_action_open_store else R.string.update_action_update) to onUpdate
            }
        V4SysAlertButton(label, action, Modifier.weight(1f), primary = true, tag = "update-banner-action")
    }
}

/**
 * 强制更新阻断页（原型 `update`）：底层模糊 + 遮罩 + 底部玻璃卡片，不可关闭（返回键与触摸都被吞掉）。
 * 下载 / 校验 / 安装沿用应用内 APK 流程；426 之后还没拿到版本信息时显示通用说明与“重新检查”。
 */
@Composable
internal fun BoxScope.ForcedUpdateOverlay(
    state: UpdateState,
    info: AppUpdateInfo?,
    currentVersion: String,
    onUpdate: () -> Unit,
    onInstall: () -> Unit,
    onRetry: () -> Unit,
    onCheck: () -> Unit,
    /** 商店渠道：唯一出口是跳转商店。 */
    storeDistribution: Boolean = false,
) {
    val colors = V4Theme.colors
    BackHandler(enabled = true) {
        // 强制更新期间不允许通过返回键关闭。
    }
    Box(
        Modifier
            .matchParentSize()
            .background(colors.overlay)
            .clickable(remember { MutableInteractionSource() }, indication = null, onClick = {})
            .testTag("update-forced-overlay"),
    )
    AnimatedVisibility(
        visible = true,
        modifier = Modifier.align(Alignment.BottomCenter),
        enter = slideInVertically(tween(300)) { it / 2 } + fadeIn(tween(200)),
    ) {
        Column(
            Modifier
                .statusBarsPadding()
                .navigationBarsPadding()
                .padding(start = 10.dp, end = 10.dp, bottom = 28.dp)
                .fillMaxWidth()
                .v4Glass(RoundedCornerShape(28.dp), opaqueWithoutSource = true)
                .verticalScroll(rememberScrollState())
                .padding(start = 20.dp, end = 20.dp, top = 26.dp, bottom = 18.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Box(Modifier.size(68.dp).background(colors.accent, RoundedCornerShape(22.dp)), contentAlignment = Alignment.Center) {
                V4Icon(R.drawable.v4_ic_data, contentDescription = null, size = 30.dp, tint = Color.White)
            }
            Text(
                appString(R.string.update_forced_title),
                style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 14.dp, bottom = 6.dp),
            )
            Text(
                if (info != null) appString(R.string.v4_update_forced_body, currentVersion, info.version) else appString(R.string.update_forced_body),
                style = V4Theme.typography.sm.copy(lineHeight = 20.sp),
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.testTag("update-forced-body"),
            )
            val notes = releaseNoteLines(info?.releaseNotes)
            if (notes.isNotEmpty()) {
                Column(
                    Modifier
                        .fillMaxWidth()
                        .padding(top = 14.dp)
                        .background(colors.neutralFill, RoundedCornerShape(14.dp))
                        .padding(horizontal = 14.dp, vertical = 10.dp),
                ) {
                    Text(appString(R.string.update_release_notes), style = V4Theme.typography.xs.copy(fontWeight = FontWeight.SemiBold), color = colors.textSecondary)
                    notes.forEach { V4SysBullet(it) }
                }
            }
            Column(Modifier.fillMaxWidth().padding(top = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                ForcedActions(state, info, onUpdate, onInstall, onRetry, onCheck, storeDistribution)
            }
            Row(Modifier.padding(top = 12.dp), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
                V4Icon(R.drawable.v4_ic_lock, contentDescription = null, size = 12.dp, tint = colors.textTertiary)
                Text(appString(R.string.forced_update_note), style = V4Theme.typography.xs, color = colors.textTertiary)
            }
        }
    }
}

@Composable
private fun androidx.compose.foundation.layout.ColumnScope.ForcedActions(
    state: UpdateState,
    info: AppUpdateInfo?,
    onUpdate: () -> Unit,
    onInstall: () -> Unit,
    onRetry: () -> Unit,
    onCheck: () -> Unit,
    storeDistribution: Boolean,
) {
    val colors = V4Theme.colors
    when {
        state is UpdateState.Downloading -> {
            V4AcctProgress(state.percent, Modifier.testTag("update-forced-progress"))
            V4SysPrimaryButton(
                text = state.percent?.let { appString(R.string.v4_update_downloading_progress, it) } ?: appString(R.string.downloading_update),
                onClick = {},
                enabled = false,
                tag = "update-forced-action",
            )
        }
        state is UpdateState.Ready -> {
            VerifiedLine(Modifier.align(Alignment.CenterHorizontally))
            if (state.awaitingInstallPermission) Caption(appString(R.string.update_awaiting_permission))
            V4SysPrimaryButton(appString(R.string.update_action_install), onInstall, tag = "update-forced-action")
        }
        state is UpdateState.Installing ->
            V4SysPrimaryButton(appString(R.string.update_installing), onClick = {}, enabled = false, loading = true, tag = "update-forced-action")
        state is UpdateState.Failed -> {
            V4SysErrorBanner(appString(updateFailureMessageRes(state.reason)), modifier = Modifier.testTag("update-forced-error"))
            V4SysPrimaryButton(appString(R.string.update_action_retry), onRetry, tag = "update-forced-action", icon = R.drawable.v4_ic_refresh)
        }
        info == null && state is UpdateState.Checking ->
            V4SysPrimaryButton(appString(R.string.checking_updates), onClick = {}, loading = true, tag = "update-forced-action")
        info == null -> {
            // 426 之后版本检查失败或没有可更新版本信息：说明 + 重新检查（重新检查确认无更新时解除阻断）。
            Text(
                appString(R.string.v4_update_link_unavailable),
                style = V4Theme.typography.sm,
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.fillMaxWidth().testTag("update-forced-error"),
            )
            V4SysPrimaryButton(appString(R.string.check_again), onCheck, tag = "update-forced-action", icon = R.drawable.v4_ic_refresh)
        }
        storeDistribution ->
            V4SysPrimaryButton(appString(R.string.update_action_open_store), onUpdate, tag = "update-forced-action")
        else ->
            V4SysPrimaryButton(
                text = formatUpdateSize(info.fileSize)?.let { appString(R.string.v4_update_download_size, it) } ?: appString(R.string.update_action_update),
                onClick = onUpdate,
                tag = "update-forced-action",
            )
    }
}

@Composable
private fun VerifiedLine(modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(6.dp), verticalAlignment = Alignment.CenterVertically) {
        V4Icon(R.drawable.v4_ic_check_circle, contentDescription = null, size = 16.dp, tint = colors.success)
        Text(appString(R.string.update_downloaded_verified), style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = colors.success)
    }
}

@Composable
private fun Caption(text: String, danger: Boolean = false, tag: String? = null) {
    val colors = V4Theme.colors
    Text(
        text,
        style = V4Theme.typography.xs,
        color = if (danger) colors.danger else colors.textSecondary,
        textAlign = TextAlign.Center,
        modifier = Modifier.fillMaxWidth().padding(top = 8.dp).then(if (tag != null) Modifier.testTag(tag) else Modifier),
    )
}
