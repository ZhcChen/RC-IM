package com.redcode.im.androidapp.ui.v4

import androidx.activity.compose.BackHandler
import androidx.annotation.DrawableRes
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.Stable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import kotlinx.coroutines.delay

/** 底部操作菜单的一项。 */
data class V4SheetAction(
    val label: String,
    @param:DrawableRes val icon: Int? = null,
    val danger: Boolean = false,
    val onClick: () -> Unit,
)

/** 遮罩：`--overlay`，180ms 淡入 / 240ms 淡出，点击关闭。 */
@Composable
private fun BoxScope.V4Scrim(visible: Boolean, onDismiss: () -> Unit) {
    val colors = V4Theme.colors
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.matchParentSize(),
        enter = fadeIn(tween(180, easing = V4Theme.motion.easing)),
        exit = fadeOut(tween(240)),
    ) {
        Box(
            Modifier
                .fillMaxSize()
                .background(colors.overlay)
                .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onDismiss),
        )
    }
}

/**
 * 底部弹层（原型 `.sheet`）：底色面板、顶部圆角 22、拖拽把手，从底部滑入（260ms 减速）/ 滑出（260ms 加速）。
 * 放在页面根 Box 的最后一个子节点；返回键关闭。
 */
@Composable
fun BoxScope.V4Sheet(
    visible: Boolean,
    onDismiss: () -> Unit,
    modifier: Modifier = Modifier,
    title: String? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    val colors = V4Theme.colors
    val motion = V4Theme.motion
    BackHandler(enabled = visible, onBack = onDismiss)
    V4Scrim(visible, onDismiss)
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.align(Alignment.BottomCenter),
        enter = slideInVertically(tween(motion.sheetInMillis, easing = motion.sheetInEasing)) { it },
        exit = slideOutVertically(tween(motion.sheetOutMillis, easing = motion.sheetOutEasing)) { it },
    ) {
        Column(
            modifier
                .fillMaxWidth()
                .background(colors.bg, V4Theme.shapes.sheetTop)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .navigationBarsPadding(),
        ) {
            Box(
                Modifier
                    .padding(top = 8.dp, bottom = 2.dp)
                    .size(38.dp, 5.dp)
                    .background(colors.badgeMuted, RoundedCornerShape(3.dp))
                    .align(Alignment.CenterHorizontally),
            )
            if (title != null) {
                Text(
                    title,
                    style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.text,
                    modifier = Modifier.padding(start = 16.dp, end = 16.dp, top = 6.dp, bottom = 10.dp),
                )
            }
            content()
        }
    }
}

/**
 * 底部操作菜单（原型 `K.sheet`）：玻璃分组（可选标题）+ 独立的“取消”玻璃按钮，左右 10、底部 28 留白，
 * 进出场同 [V4Sheet]。
 */
@Composable
fun BoxScope.V4ActionSheet(
    visible: Boolean,
    actions: List<V4SheetAction>,
    onDismiss: () -> Unit,
    title: String? = null,
    cancelLabel: String? = null,
) {
    val colors = V4Theme.colors
    val motion = V4Theme.motion
    val shape = V4Theme.shapes.sheet
    BackHandler(enabled = visible, onBack = onDismiss)
    V4Scrim(visible, onDismiss)
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.align(Alignment.BottomCenter),
        enter = slideInVertically(tween(motion.sheetInMillis, easing = motion.sheetInEasing)) { it },
        exit = slideOutVertically(tween(motion.sheetOutMillis, easing = motion.sheetOutEasing)) { it },
    ) {
        Column(
            Modifier
                .fillMaxWidth()
                .navigationBarsPadding()
                .padding(start = 10.dp, end = 10.dp, bottom = 28.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Column(Modifier.fillMaxWidth().v4Glass(shape, opaqueWithoutSource = true)) {
                val separator = colors.separator
                if (title != null) {
                    Text(
                        title,
                        style = V4Theme.typography.sm,
                        color = colors.textSecondary,
                        textAlign = TextAlign.Center,
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(start = 16.dp, end = 16.dp, top = 14.dp, bottom = 10.dp),
                    )
                }
                actions.forEachIndexed { index, action ->
                    val divider = index > 0 || title != null
                    Row(
                        Modifier
                            .fillMaxWidth()
                            .heightIn(min = 54.dp)
                            .drawBehind {
                                if (divider) drawLine(separator, Offset(0f, 0f), Offset(size.width, 0f), 1.dp.toPx())
                            }
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button) {
                                action.onClick()
                                onDismiss()
                            },
                        horizontalArrangement = Arrangement.spacedBy(10.dp, Alignment.CenterHorizontally),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        val tint = if (action.danger) colors.danger else colors.accent
                        if (action.icon != null) V4Icon(action.icon, contentDescription = null, tint = tint)
                        Text(action.label, style = V4Theme.typography.lg, color = tint)
                    }
                }
            }
            Box(
                Modifier
                    .fillMaxWidth()
                    .heightIn(min = 56.dp)
                    .v4Glass(shape, opaqueWithoutSource = true)
                    .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onDismiss),
                contentAlignment = Alignment.Center,
            ) {
                Text(
                    cancelLabel ?: androidx.compose.ui.res.stringResource(R.string.v4_action_cancel),
                    style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                    color = colors.accent,
                )
            }
        }
    }
}

/** 轻提示状态：[show] 替换当前提示并重新计时（原型 1.7s）。 */
@Stable
class V4ToastState {
    var message by mutableStateOf<String?>(null)
        private set
    internal var serial by mutableIntStateOf(0)
        private set

    fun show(text: String) {
        message = text
        serial++
    }

    fun dismiss() {
        message = null
    }
}

@Composable
fun rememberV4ToastState(): V4ToastState = remember { V4ToastState() }

/** 轻提示（原型 `.kit-toast.glass`）：距顶 64dp 居中的玻璃胶囊，缩放 0.88→1 弹出。放在页面根 Box 里。 */
@Composable
fun BoxScope.V4ToastHost(state: V4ToastState, modifier: Modifier = Modifier) {
    val colors = V4Theme.colors
    val durationMillis = V4Theme.motion.toastMillis
    // 退场动画期间 message 已清空，用普通数组记住最后一条文字（不是快照状态，组合中写入不会触发重组回写）。
    val last = remember { arrayOf("") }
    state.message?.let { last[0] = it }
    LaunchedEffect(state.serial) {
        if (state.message != null) {
            delay(durationMillis)
            state.dismiss()
        }
    }
    AnimatedVisibility(
        visible = state.message != null,
        modifier = modifier
            .align(Alignment.TopCenter)
            .padding(top = 64.dp),
        enter = fadeIn(tween(200)) + scaleIn(tween(200, easing = V4Theme.motion.easing), initialScale = 0.88f),
        exit = fadeOut(tween(200)) + scaleOut(tween(200), targetScale = 0.94f),
    ) {
        Box(
            Modifier
                .v4Glass(RoundedCornerShape(999.dp))
                .padding(horizontal = 18.dp, vertical = 10.dp),
        ) {
            Text(last[0], style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium), color = colors.text, maxLines = 1)
        }
    }
}

/** 直接显示的静态提示（预览页截图用，不计时）。 */
@Composable
fun V4Toast(text: String, modifier: Modifier = Modifier) {
    Box(
        modifier
            .v4Glass(RoundedCornerShape(999.dp))
            .padding(horizontal = 18.dp, vertical = 10.dp),
    ) {
        Text(text, style = V4Theme.typography.sm.copy(fontWeight = FontWeight.Medium), color = V4Theme.colors.text, maxLines = 1)
    }
}
