package com.redcode.im.androidapp.feature.settings.v4

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4Alert
import com.redcode.im.androidapp.ui.v4.V4BackButton
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Sheet
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.V4TopBarStyle
import com.redcode.im.androidapp.ui.v4.shell.V4ShellChrome

/**
 * 服务端“发送链接预览”（`link_preview_enabled`）：关闭时聊天输入框不再解析链接预览（服务端本来也会丢弃 token）。
 * 外壳按 [V4UserSettingsState.sendsLinkPreviews] 提供，默认开启。
 */
val LocalV4LinkPreviewSendEnabled = staticCompositionLocalOf { true }

/** 设置子页骨架（原型 `page(back, title, body)`）：分组底色顶栏 + 可滚动内容 + 页面内浮层（轻提示）。 */
@Composable
internal fun V4StScaffold(
    title: String,
    onBack: (() -> Unit)?,
    modifier: Modifier = Modifier,
    topBar: (@Composable () -> Unit)? = null,
    actions: (@Composable RowScope.() -> Unit)? = null,
    bottomInset: Dp = 0.dp,
    scrollable: Boolean = true,
    overlay: @Composable BoxScope.() -> Unit = {},
    content: @Composable ColumnScope.() -> Unit,
) {
    V4ShellChrome {
        Box(modifier.fillMaxSize().background(V4Theme.colors.groupedBackground)) {
            // 输入法弹出时内容区缩到键盘上方（分组名称等输入框），可继续滚动到下方的行。
            Column(Modifier.fillMaxSize().imePadding()) {
                if (topBar != null) {
                    topBar()
                } else {
                    V4TopBar(
                        title = title,
                        style = V4TopBarStyle.Grouped,
                        navigation = onBack?.let { back -> { V4BackButton(back, Modifier.testTag("settings-v4-back")) } },
                        actions = actions,
                    )
                }
                Column(
                    Modifier
                        .weight(1f)
                        .fillMaxWidth()
                        .then(if (scrollable) Modifier.verticalScroll(rememberScrollState()) else Modifier),
                ) {
                    Spacer(Modifier.height(6.dp))
                    content()
                    Spacer(Modifier.height(24.dp + bottomInset))
                    Box(Modifier.navigationBarsPadding())
                }
            }
            overlay()
        }
    }
}

/** 单选底部菜单（隐私选项、语言等）：标题 + 选项行，当前项带勾。放在全屏浮层里，盖住悬浮底栏。 */
@Composable
internal fun V4StChoiceSheet(
    title: String,
    options: List<String>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    onDismissed: () -> Unit,
    testTagPrefix: String,
) {
    V4OverlayHost(onDismissed = onDismissed) { visible, dismiss ->
        V4Sheet(visible = visible, onDismiss = dismiss, title = title) {
            options.forEachIndexed { index, label ->
                V4ListRow(
                    label = label,
                    trailing = V4RowTrailing.Check(index == selectedIndex),
                    divider = index > 0,
                    modifier = Modifier.testTag("$testTagPrefix-$index"),
                    onClick = {
                        if (index != selectedIndex) onSelect(index)
                        dismiss()
                    },
                )
            }
            Spacer(Modifier.height(12.dp))
        }
    }
}

/** 确认框（退出登录、重置通知、删除分组）。 */
@Composable
internal fun V4StConfirm(
    title: String,
    text: String?,
    confirmLabel: String,
    onConfirm: () -> Unit,
    onDismissed: () -> Unit,
    danger: Boolean = true,
    confirmTestTag: String? = null,
) {
    V4OverlayHost(onDismissed = onDismissed) { visible, dismiss ->
        V4Alert(
            visible = visible,
            title = title,
            text = text,
            confirmLabel = confirmLabel,
            cancelLabel = appString(R.string.cancel),
            danger = danger,
            confirmTestTag = confirmTestTag,
            // V4Alert 在确认后自己调用 onDismiss。
            onConfirm = onConfirm,
            onDismiss = dismiss,
        )
    }
}
