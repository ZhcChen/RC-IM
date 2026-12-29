package com.redcode.im.androidapp.feature.system

import androidx.compose.ui.graphics.graphicsLayer

import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.keyframes
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.systemBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.setValue
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.feature.permissions.PermissionRecoveryPrompt
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Avatar
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.v4Glass

/**
 * 权限引导页（原型 `perm/notify[/blocked]`；相机 / 麦克风按同一版式）：插画、标题、说明、三步、主按钮 + 稍后。
 * 作为全屏对话框显示，盖住当前页面；[onAction] 由调用方决定是弹系统权限框还是去系统设置。
 */
@Composable
fun V4PermissionGuideDialog(
    guide: V4PermissionGuide,
    onAction: () -> Unit,
    onDismiss: () -> Unit,
) {
    Dialog(onDismissRequest = onDismiss, properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)) {
        V4PermissionGuidePage(guide, onAction, onDismiss)
    }
}

@Composable
fun V4PermissionGuidePage(
    guide: V4PermissionGuide,
    onAction: () -> Unit,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    Column(modifier.fillMaxSize().background(colors.bg).systemBarsPadding().testTag("permission-guide-${guide.kind.name.lowercase()}")) {
        V4TopBar(title = null, navigation = { V4BackButton(onDismiss, Modifier.testTag("permission-guide-back")) })
        Column(
            Modifier.weight(1f).fillMaxWidth().verticalScroll(rememberScrollState()).padding(horizontal = 28.dp).padding(top = 8.dp, bottom = 30.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            PermissionArt(guide.kind)
            Text(
                appString(guide.title),
                style = V4Theme.typography.xl.copy(fontWeight = FontWeight.Bold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(top = 18.dp, bottom = 8.dp).testTag("permission-guide-title"),
            )
            Text(
                appString(guide.body),
                style = V4Theme.typography.md.copy(lineHeight = 22.sp),
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
            )
            Column(
                Modifier
                    .padding(top = 20.dp)
                    .fillMaxWidth()
                    .background(colors.bgSecondary, RoundedCornerShape(14.dp))
                    .padding(vertical = 6.dp),
            ) {
                guide.steps.forEachIndexed { index, step -> V4SysStep(index + 1, appString(step)) }
            }
            Column(Modifier.padding(top = 24.dp).fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(10.dp)) {
                V4SysPrimaryButton(appString(guide.actionLabel), onAction, tag = "permission-guide-action")
                V4SysPrimaryButton(appString(R.string.v4_perm_later), onDismiss, tag = "permission-guide-later", ghost = true)
            }
        }
    }
}

/** 插画：主色浅底大圆 + 图标（通知为摇铃动效 + 示意通知卡片）。 */
@Composable
private fun PermissionArt(kind: V4PermissionKind) {
    val colors = V4Theme.colors
    Box(Modifier.fillMaxWidth().height(if (kind == V4PermissionKind.Notification) 190.dp else 140.dp), contentAlignment = Alignment.TopCenter) {
        val angleState =
            if (kind == V4PermissionKind.Notification) {
                val transition = rememberInfiniteTransition(label = "bellRing")
                transition.animateFloat(
                    initialValue = 0f,
                    targetValue = 0f,
                    animationSpec = infiniteRepeatable(
                        keyframes {
                            durationMillis = 1800
                            0f at 0
                            14f at 180
                            -14f at 360
                            14f at 540
                            -14f at 720
                            0f at 1080
                        },
                        RepeatMode.Restart,
                    ),
                    label = "bellAngle",
                )
            } else {
                null
            }
        Box(Modifier.padding(top = 12.dp).size(120.dp).background(colors.accentSoft, CircleShape), contentAlignment = Alignment.Center) {
            V4Icon(
                kind.icon,
                contentDescription = null,
                size = 56.dp,
                tint = colors.accent,
                modifier = if (angleState != null) Modifier.graphicsLayer { rotationZ = angleState.value } else Modifier,
            )
        }
        if (kind == V4PermissionKind.Notification) {
            Row(
                Modifier
                    .align(Alignment.BottomCenter)
                    .fillMaxWidth()
                    .v4Glass(RoundedCornerShape(18.dp), opaqueWithoutSource = true)
                    .padding(horizontal = 12.dp, vertical = 10.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                V4Avatar("Ana López", size = 36.dp)
                Column(Modifier.weight(1f)) {
                    Text("Ana López", style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold), color = colors.text, maxLines = 1)
                    Text(
                        appString(R.string.v4_perm_notification_sample),
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                Text(appString(R.string.v4_perm_notification_now), style = V4Theme.typography.xs, color = colors.textTertiary)
            }
        }
    }
}

/**
 * 权限被拒后的页内提示条（v4 危险浅底 + 文字 + 操作 + 关闭）；系统不再弹框时点操作先打开 [kind] 的权限引导页，
 * 引导页主按钮再执行 [onAction]（去系统设置）。
 */
@Composable
fun V4PermissionRecoveryBanner(
    prompt: PermissionRecoveryPrompt,
    kind: V4PermissionKind,
    testTagPrefix: String,
    onAction: () -> Unit,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val colors = V4Theme.colors
    var guideVisible by remember { mutableStateOf(false) }
    Row(
        modifier
            .fillMaxWidth()
            .padding(horizontal = 16.dp, vertical = 8.dp)
            .background(colors.danger.copy(alpha = 0.10f), RoundedCornerShape(14.dp))
            .padding(start = 12.dp, end = 4.dp, top = 6.dp, bottom = 6.dp)
            .testTag("$testTagPrefix-banner"),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        V4Icon(kind.icon, contentDescription = null, size = 18.dp, tint = colors.danger)
        Text(prompt.message, style = V4Theme.typography.sm.copy(lineHeight = 20.sp), color = colors.danger, modifier = Modifier.weight(1f))
        Text(
            prompt.actionLabel,
            style = V4Theme.typography.sm.copy(fontWeight = FontWeight.SemiBold),
            color = colors.link,
            modifier = Modifier
                .clickable(role = Role.Button) { if (prompt.opensAppSettings) guideVisible = true else onAction() }
                .padding(8.dp)
                .testTag("$testTagPrefix-action"),
        )
        Box(
            Modifier.size(32.dp).clickable(role = Role.Button, onClick = onDismiss).testTag("$testTagPrefix-dismiss"),
            contentAlignment = Alignment.Center,
        ) {
            V4Icon(R.drawable.v4_ic_close, contentDescription = appString(R.string.close), size = 16.dp, tint = colors.textSecondary)
        }
    }
    if (guideVisible) {
        V4PermissionGuide.make(kind, V4PermissionState.Denied)?.let { guide ->
            V4PermissionGuideDialog(
                guide = guide,
                onAction = {
                    guideVisible = false
                    onAction()
                },
                onDismiss = { guideVisible = false },
            )
        }
    }
}
