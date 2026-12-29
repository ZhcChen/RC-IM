package com.redcode.im.androidapp.ui.v4

import android.graphics.BitmapFactory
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
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.painter.BitmapPainter
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.DialogWindowProvider
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * 全屏浮层宿主：把底部菜单、确认弹窗放进独立窗口，盖住导航外壳的悬浮底栏（原型里遮罩铺满整个屏幕）。
 *
 * [content] 里放 [V4ActionSheet] / [V4Alert] 等带进出场动画的浮层，把 `visible` 传给它们；
 * 关闭走 `dismiss`：先播退场动画，结束后回调 [onDismissed]（调用方在这里把宿主移出组合）。
 */
@Composable
fun V4OverlayHost(
    onDismissed: () -> Unit,
    content: @Composable BoxScope.(visible: Boolean, dismiss: () -> Unit) -> Unit,
) {
    var visible by remember { mutableStateOf(false) }
    var closing by remember { mutableStateOf(false) }
    val scope = rememberCoroutineScope()
    val exitMillis = V4Theme.motion.sheetOutMillis.toLong()
    val latestOnDismissed by rememberUpdatedState(onDismissed)
    val dismiss: () -> Unit = {
        if (!closing) {
            closing = true
            visible = false
            scope.launch {
                delay(exitMillis)
                latestOnDismissed()
            }
        }
    }
    Dialog(
        onDismissRequest = dismiss,
        properties = DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false),
    ) {
        // 遮罩由浮层自己画（带淡入淡出），关掉对话框窗口自带的压暗和窗口动画。
        val window = (LocalView.current.parent as? DialogWindowProvider)?.window
        SideEffect {
            window?.setDimAmount(0f)
            window?.setWindowAnimations(0)
        }
        LaunchedEffect(Unit) { visible = true }
        Box(Modifier.fillMaxSize()) { content(visible, dismiss) }
    }
}

/**
 * 确认弹窗（原型 `K.alert` / `.kalert.glass`）：宽 290、圆角 22，标题 + 说明 + 两个等宽按钮，
 * 进场 0.88→1 轻回弹 220ms。放在 [V4OverlayHost] 或页面根 Box 里。
 */
@Composable
fun BoxScope.V4Alert(
    visible: Boolean,
    title: String,
    confirmLabel: String,
    onConfirm: () -> Unit,
    onDismiss: () -> Unit,
    text: String? = null,
    cancelLabel: String? = null,
    danger: Boolean = false,
    confirmTestTag: String? = null,
    /** 019：弹窗里的可选勾选项（如“同时为对方删除”）。 */
    option: V4AlertOption? = null,
) {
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
    AnimatedVisibility(
        visible = visible,
        modifier = Modifier.align(Alignment.Center),
        enter = scaleIn(tween(220, easing = CubicBezierEasing(0.34f, 1.4f, 0.64f, 1f)), initialScale = 0.88f) + fadeIn(tween(220)),
        exit = scaleOut(tween(200), targetScale = 0.94f) + fadeOut(tween(200)),
    ) {
        Column(
            Modifier
                .width(290.dp)
                .v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .padding(start = 18.dp, end = 18.dp, top = 20.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Text(
                title,
                style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(bottom = 6.dp),
            )
            if (text != null) {
                Text(
                    text,
                    style = V4Theme.typography.sm.copy(lineHeight = V4Theme.typography.sm.fontSize * 1.5f),
                    color = colors.textSecondary,
                    textAlign = TextAlign.Center,
                )
            }
            if (option != null) {
                Row(
                    Modifier
                        .fillMaxWidth()
                        .padding(top = 12.dp)
                        .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Checkbox) {
                            option.onCheckedChange(!option.checked)
                        }
                        .then(if (option.testTag != null) Modifier.testTag(option.testTag) else Modifier),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    V4Check(checked = option.checked)
                    Text(option.label, style = V4Theme.typography.sm, color = colors.text, modifier = Modifier.weight(1f))
                }
            }
            Row(
                Modifier.fillMaxWidth().padding(top = 14.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                AlertButton(
                    label = cancelLabel ?: androidx.compose.ui.res.stringResource(com.redcode.im.androidapp.R.string.v4_action_cancel),
                    background = colors.neutralFill,
                    foreground = colors.text,
                    onClick = onDismiss,
                    modifier = Modifier.weight(1f),
                )
                AlertButton(
                    label = confirmLabel,
                    background = if (danger) colors.danger else colors.accent,
                    foreground = Color.White,
                    onClick = {
                        onConfirm()
                        onDismiss()
                    },
                    modifier = Modifier.weight(1f).then(if (confirmTestTag != null) Modifier.testTag(confirmTestTag) else Modifier),
                )
            }
        }
    }
}

/** [V4Alert] 的勾选项。 */
data class V4AlertOption(
    val label: String,
    val checked: Boolean,
    val onCheckedChange: (Boolean) -> Unit,
    val testTag: String? = null,
)

@Composable
private fun AlertButton(label: String, background: Color, foreground: Color, onClick: () -> Unit, modifier: Modifier) {
    Box(
        modifier
            .height(44.dp)
            .background(background, RoundedCornerShape(22.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        Text(label, style = V4Theme.typography.button, color = foreground, maxLines = 1)
    }
}

/** 头像缓存键：[objectKey] 优先，为空时回落 [avatarUrl]，都为空返回 null（只显示首字母）。 */
internal fun v4AvatarCacheKey(objectKey: String?, avatarUrl: String?): String? =
    objectKey?.takeIf { it.isNotBlank() } ?: avatarUrl?.takeIf { it.isNotBlank() }

/**
 * 带图片缓存的 v4 头像：有头像图片（[objectKey]）且已缓存 / 下载成功时显示图片，否则是七色渐变 + 首字母
 * （[V4Avatar]）。加载逻辑与 v3 的 `CachedAvatarBadge` 相同，沿用同一个头像缓存。
 */
@Composable
fun V4CachedAvatar(
    kind: CachedAvatarKind,
    entityId: String?,
    objectKey: String?,
    name: String,
    token: String,
    avatarCacheRepository: AvatarCacheRepository?,
    modifier: Modifier = Modifier,
    size: Dp = 54.dp,
    online: Boolean = false,
    saved: Boolean = false,
    /**
     * `avatar_url`：[objectKey] 为空时作“有头像”标记与缓存键回落。不直接 GET 这个地址（可能是私有桶直链会 403），
     * 仍走 `/users/{id}/avatar/url` 等已签名的下载地址接口；加载失败静默回到首字母。
     */
    avatarUrl: String? = null,
) {
    val key = v4AvatarCacheKey(objectKey, avatarUrl)
    val id = entityId?.takeIf { it.isNotBlank() }
    val latestToken by androidx.compose.runtime.rememberUpdatedState(token)
    val pixelBucket = if (size.value <= 44f) 144 else 192
    val memoryKey =
        if (!saved && key != null && id != null) {
            "avatar:$kind|$id|$key|$pixelBucket"
        } else {
            null
        }
    var bitmap by remember(memoryKey) {
        mutableStateOf(com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memoryKey))
    }
    LaunchedEffect(kind, id, key, memoryKey, avatarCacheRepository) {
        if (saved || key == null || id == null || memoryKey == null) {
            bitmap = null
            return@LaunchedEffect
        }
        com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memoryKey)?.let {
            bitmap = it
            return@LaunchedEffect
        }
        val repository = avatarCacheRepository ?: return@LaunchedEffect
        val currentToken = latestToken
        val cached =
            when (kind) {
                CachedAvatarKind.CurrentUser -> repository.loadCurrentUserAvatar(userId = id, objectKey = key, token = currentToken)
                CachedAvatarKind.User -> repository.loadUserAvatar(userId = id, objectKey = key, token = currentToken)
                CachedAvatarKind.Room -> repository.loadRoomAvatar(roomId = id, objectKey = key, token = currentToken)
            }
        val path = cached?.localPath ?: return@LaunchedEffect
        val decoded = com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.decodeSampled(path, pixelBucket) ?: return@LaunchedEffect
        com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.put(memoryKey, decoded)
        bitmap = decoded
    }
    val painter = remember(bitmap) { bitmap?.let(::BitmapPainter) }
    V4Avatar(
        name = name,
        modifier = modifier,
        size = size,
        // 色号按实体 id 取，改名后颜色不变。
        colorIndex = v4AvatarColorIndex(id ?: name),
        image = painter,
        online = online,
        saved = saved,
    )
}
