package com.redcode.im.androidapp.ui.v4.shell

import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.os.Build
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.TransformOrigin
import androidx.compose.ui.graphics.toArgb
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.core.view.WindowCompat
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4BottomBar
import com.redcode.im.androidapp.ui.v4.V4BottomBarItem
import com.redcode.im.androidapp.ui.v4.V4GlassState
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.V4TopBar
import com.redcode.im.androidapp.ui.v4.v4Glass
import com.redcode.im.androidapp.ui.v4.v4MaterialColorScheme

/**
 * 外壳给页面的留白约定。
 *
 * - [tabContentBottom]：Tab 根页的列表要在末尾追加的留白（悬浮底栏 + 系统导航栏），内容从玻璃底栏下方滚过。
 * - [nestedSubpage]：Tab 内部自己管理的子页（联系人、设置 Tab 的二级页，不经主栈）用来避让系统导航栏。
 *
 * 不在外壳里（主栈子页面、单独测试页面）时取默认值，页面行为与 v3 一致。
 */
@Immutable
data class V4ShellInsets(
    val tabContentBottom: Dp = 0.dp,
    val nestedSubpage: Modifier = Modifier,
)

val LocalV4ShellInsets = staticCompositionLocalOf { V4ShellInsets() }

/** 原型 Tab 根页列表末尾的留白（`<div style="height:96px">`）：底栏 56 + 上下间距。 */
val V4ShellTabContentSpacer: Dp = 96.dp

/**
 * 外壳自己的界面元素（顶栏、底栏、菜单）使用 v4 的 Material 配色；v3 页面仍在 RedCodeTheme 里。
 * v4 令牌（[V4Theme]）由应用根部提供，这里只切换 MaterialTheme。
 */
@Composable
fun V4ShellChrome(content: @Composable () -> Unit) {
    MaterialTheme(colorScheme = v4MaterialColorScheme(V4Theme.colors), content = content)
}

/** Tab 根页顶栏：标题取 Tab 名称（“我的”不显示标题），底色按 Tab 取白底或分组底色。 */
@Composable
fun V4ShellTabTopBar(
    tab: V4ShellTab,
    modifier: Modifier = Modifier,
    navigation: (@Composable RowScope.() -> Unit)? = null,
    actions: (@Composable RowScope.() -> Unit)? = null,
) {
    V4ShellChrome {
        V4TopBar(
            title = if (tab.showsTitle) appString(tab.labelRes) else null,
            modifier = modifier.testTag("v4-top-bar-${tab.key}"),
            style = tab.topBarStyle,
            navigation = navigation,
            actions = actions,
        )
    }
}

/** 顶栏底色（也是 Tab 根页状态栏区域的底色）。 */
@Composable
fun v4ShellTopBarColor(tab: V4ShellTab): Color =
    when (tab.topBarStyle) {
        com.redcode.im.androidapp.ui.v4.V4TopBarStyle.Grouped -> V4Theme.colors.groupedBackground
        com.redcode.im.androidapp.ui.v4.V4TopBarStyle.Plain -> V4Theme.colors.bg
    }

/**
 * 悬浮玻璃底栏：四个 Tab，切换只做选中底色淡入 + 轻微放大（[V4BottomBar]）。
 * 放在系统导航栏之上；[avatar] 画“我的”Tab 的头像。
 */
@Composable
fun V4ShellBottomBar(
    selected: V4ShellTab,
    items: List<V4BottomBarItem>,
    onSelect: (V4ShellTab) -> Unit,
    modifier: Modifier = Modifier,
    glassState: V4GlassState? = null,
    position: (() -> Float)? = null,
    avatar: (@Composable (V4BottomBarItem) -> Unit)? = null,
) {
    V4ShellChrome {
        V4BottomBar(
            position = position,
            items = items,
            selectedKey = selected.key,
            onSelect = { key -> onSelect(V4ShellTab.fromKey(key)) },
            modifier = modifier.navigationBarsPadding(),
            glassState = glassState,
            testTag = "bottom-navigation",
            groupedBackdrop = selected.topBarStyle == com.redcode.im.androidapp.ui.v4.V4TopBarStyle.Grouped,
            avatar = avatar,
        )
    }
}

/**
 * 聊天页右上角“+”下拉菜单（原型 `.cl-pop.glass`）：宽 200、圆角 18、上下内边距 6，每项高 46、图标主色；
 * 位于顶栏下沿（距屏幕内容顶部 54dp、右 12dp）。遮罩为 `--overlay` 的 45%。
 * 进场从右上角放大（0.88→1，200ms 轻回弹），退场淡出缩小到 0.94。放在外壳根 Box 的最后，盖住底栏。
 */
@Composable
fun BoxScope.V4PlusMenu(
    visible: Boolean,
    onDismiss: () -> Unit,
    onAction: (V4PlusMenuAction) -> Unit,
    glassState: V4GlassState? = null,
) {
    V4ShellChrome {
        val colors = V4Theme.colors
        val origin = TransformOrigin(1f, 0f)
        BackHandler(enabled = visible, onBack = onDismiss)
        AnimatedVisibility(
            visible = visible,
            modifier = Modifier.matchParentSize(),
            enter = fadeIn(tween(180, easing = V4Theme.motion.easing)),
            exit = fadeOut(tween(240)),
        ) {
            Box(
                Modifier
                    .fillMaxSize()
                    .background(colors.overlay.copy(alpha = colors.overlay.alpha * 0.45f))
                    .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onDismiss)
                    .testTag("chat-list-menu-scrim"),
            )
        }
        AnimatedVisibility(
            visible = visible,
            modifier = Modifier
                .align(Alignment.TopEnd)
                .statusBarsPadding()
                .padding(top = 54.dp, end = 12.dp),
            enter = scaleIn(tween(200, easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f)), initialScale = 0.88f, transformOrigin = origin) +
                fadeIn(tween(200)),
            exit = scaleOut(tween(200), targetScale = 0.94f, transformOrigin = origin) + fadeOut(tween(200)),
        ) {
            val separator = colors.separator
            Column(
                Modifier
                    .width(200.dp)
                    .v4Glass(RoundedCornerShape(18.dp), state = glassState, opaqueWithoutSource = true)
                    .padding(vertical = 6.dp)
                    .testTag("chat-list-menu-popup"),
            ) {
                V4PlusMenuAction.entries.forEachIndexed { index, action ->
                    val interaction = remember { MutableInteractionSource() }
                    val pressed by interaction.collectIsPressedAsState()
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(46.dp)
                            .background(if (pressed) colors.bgHover else Color.Transparent)
                            .drawBehind {
                                if (index > 0) {
                                    drawLine(separator, Offset(0f, 0.5.dp.toPx()), Offset(size.width, 0.5.dp.toPx()), 1.dp.toPx())
                                }
                            }
                            .clickable(interaction, indication = null, role = Role.Button) {
                                onDismiss()
                                onAction(action)
                            }
                            .testTag(action.testTag)
                            .padding(horizontal = 16.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        V4Icon(action.iconRes, contentDescription = null, tint = colors.accent)
                        Text(
                            appString(action.labelRes),
                            style = V4Theme.typography.md,
                            color = colors.text,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                }
            }
        }
    }
}

private tailrec fun Context.findActivity(): Activity? =
    when (this) {
        is Activity -> this
        is ContextWrapper -> if (baseContext === this) null else baseContext.findActivity()
        else -> null
    }

/**
 * 把系统栏图标颜色（以及 Android 14 及以下的系统栏底色）同步到窗口。
 * Android 15 起强制边到边，系统栏透明，底色由下方内容决定，只需设置图标深浅。
 */
@Composable
fun V4ShellSystemBarsEffect(
    icons: V4SystemBarIcons,
    statusBarColor: Color,
    navigationBarColor: Color,
) {
    val view = LocalView.current
    if (view.isInEditMode) return
    val window = remember(view) { view.context.findActivity()?.window } ?: return
    SideEffect {
        WindowCompat.getInsetsController(window, view).apply {
            isAppearanceLightStatusBars = !icons.statusBarLightIcons
            isAppearanceLightNavigationBars = !icons.navigationBarLightIcons
        }
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.VANILLA_ICE_CREAM) {
            @Suppress("DEPRECATION")
            window.statusBarColor = statusBarColor.toArgb()
            // API 24-25 不支持浅色导航栏图标（SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR 自 API 26 引入），
            // 浅色主题下强设白底会导致白色三键导航图标隐身，故 API 24-25 保持深色底。
            val effectiveNavColor =
                if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O && !icons.navigationBarLightIcons) {
                    Color.Black
                } else {
                    navigationBarColor
                }
            @Suppress("DEPRECATION")
            window.navigationBarColor = effectiveNavColor.toArgb()
        }
    }
}
