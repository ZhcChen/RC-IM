package com.redcode.im.androidapp.feature.settings

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.media.ExifInterface
import android.net.Uri
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import com.redcode.im.androidapp.R
import com.redcode.im.androidapp.data.media.AvatarCacheRepository
import com.redcode.im.androidapp.feature.settings.v4.V4AcctField
import com.redcode.im.androidapp.feature.settings.v4.V4AcctNote
import com.redcode.im.androidapp.feature.settings.v4.V4StScaffold
import com.redcode.im.androidapp.ui.components.CachedAvatarKind
import com.redcode.im.androidapp.ui.i18n.AppText
import com.redcode.im.androidapp.ui.i18n.appString
import com.redcode.im.androidapp.ui.v4.V4CachedAvatar
import com.redcode.im.androidapp.ui.v4.V4Icon
import com.redcode.im.androidapp.ui.v4.V4ListRow
import com.redcode.im.androidapp.ui.v4.V4OverlayHost
import com.redcode.im.androidapp.ui.v4.V4RoundButton
import com.redcode.im.androidapp.ui.v4.V4RowTrailing
import com.redcode.im.androidapp.ui.v4.V4Section
import com.redcode.im.androidapp.ui.v4.V4Spinner
import com.redcode.im.androidapp.ui.v4.V4Theme
import com.redcode.im.androidapp.ui.v4.v4Glass
import java.io.ByteArrayOutputStream
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext

/**
 * 编辑资料（v4 外观，原型 `profile/edit` / `profile/edit/avatar`，011 T031）：96 头像 + 相机角标 + “更换头像”、
 * 昵称（计数 n/50）、账号分组，顶栏右侧“保存”；选图后弹出头像确认框（裁剪预览、取消 / 上传）。
 * 校验、头像压缩与上传、错误文案沿用 [ProfileViewModel]；019 FR-022 起显示个人简介（≤70 字，实时剩余字数），手机号仍不显示。
 */
@Composable
fun ProfileScreen(
    viewModel: ProfileViewModel,
    accessToken: String,
    avatarCacheRepository: AvatarCacheRepository?,
    onBack: () -> Unit,
) {
    val state by viewModel.uiState.collectAsStateWithLifecycle()
    androidx.compose.runtime.LaunchedEffect(viewModel) { viewModel.loadSignature() }
    val user = state.user ?: return
    val context = LocalContext.current
    val colors = V4Theme.colors
    val avatarReadError = appString(R.string.avatar_read_failed)
    val avatarPicker =
        rememberLauncherForActivityResult(ActivityResultContracts.GetContent()) { uri ->
            if (uri != null) {
                viewModel.prepareAvatar(
                    readPayload = { readAvatarPayload(context.applicationContext, uri) },
                    errorMessage = avatarReadError,
                )
            }
        }
    val busy = v4ProfileAvatarBusy(state)
    val pickAvatar = { if (!busy) avatarPicker.launch("image/*") }
    V4StScaffold(
        title = appString(R.string.g2_profile_title),
        onBack = onBack,
        modifier = Modifier.testTag("profile-screen"),
        actions = {
            V4RoundButton(
                onClick = { if (state.canSave) viewModel.save() },
                modifier = Modifier.alpha(if (state.canSave) 1f else 0.4f).testTag("profile-save"),
                text = appString(v4ProfileSaveLabel(state.isSaving)),
            )
        },
        overlay = {
            state.pendingAvatar?.let { bytes ->
                V4OverlayHost(onDismissed = viewModel::cancelAvatar) { visible, dismiss ->
                    V4ProfileAvatarConfirm(
                        visible = visible,
                        bytes = bytes,
                        errorMessage = state.errorMessage,
                        isUploading = state.isUploadingAvatar,
                        onCancel = { if (!state.isUploadingAvatar) dismiss() },
                        onConfirm = viewModel::confirmAvatar,
                    )
                }
            }
        },
    ) {
        // 头像（原型 `.st-edit-av`）
        Column(
            Modifier.fillMaxWidth().padding(top = 12.dp, bottom = 18.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Box(
                Modifier.clickable(remember { MutableInteractionSource() }, indication = null, enabled = !busy, role = Role.Button, onClick = pickAvatar),
            ) {
                V4CachedAvatar(
                    kind = CachedAvatarKind.CurrentUser,
                    entityId = user.id,
                    objectKey = user.avatarObjectKey,
                    avatarUrl = user.avatarUrl,
                    name = v4ProfileAvatarName(state.nickname, user.displayName),
                    token = accessToken,
                    avatarCacheRepository = avatarCacheRepository,
                    size = 96.dp,
                )
                Box(
                    Modifier
                        .align(Alignment.BottomEnd)
                        .size(30.dp)
                        .border(2.dp, colors.groupedBackground, CircleShape)
                        .padding(2.dp)
                        .background(colors.accent, CircleShape),
                    contentAlignment = Alignment.Center,
                ) {
                    V4Icon(R.drawable.v4_ic_camera, contentDescription = null, size = 14.dp, tint = Color.White)
                }
            }
            Box(Modifier.heightIn(min = 30.dp), contentAlignment = Alignment.Center) {
                if (busy) {
                    V4Spinner(size = 18.dp)
                } else {
                    Text(
                        appString(R.string.g2_change_avatar),
                        style = V4Theme.typography.md.copy(fontWeight = FontWeight.Medium),
                        color = colors.accent,
                        modifier = Modifier
                            .clickable(remember { MutableInteractionSource() }, indication = null, role = Role.Button, onClick = pickAvatar)
                            .padding(horizontal = 8.dp, vertical = 4.dp)
                            .testTag("profile-avatar-picker"),
                    )
                }
            }
        }
        V4AcctField(
            value = state.nickname,
            onValueChange = viewModel::onNicknameChange,
            tag = "profile-nickname",
            label = appString(R.string.g2_nickname),
            placeholder = appString(R.string.g2_nickname),
            hint = v4ProfileNicknameCounter(state.nickname),
        )
        // 019 FR-022：个人简介（≤70 字，按 Unicode 字符计；空表示清空），实时显示剩余字数。
        if (state.signatureEditable) {
            V4AcctField(
                value = state.signature,
                onValueChange = viewModel::onSignatureChange,
                tag = "profile-signature",
                label = appString(R.string.v4_019p_bio_label),
                placeholder = appString(R.string.v4_019p_bio_placeholder),
                hint = appString(R.string.v4_019p_bio_remaining, com.redcode.im.androidapp.data.profile.ProfileSignatureRules.remaining(state.signature)),
                minLines = 2,
            )
        }
        v4ProfilePageError(state)?.let { V4AcctNote(it, warn = true, textTag = "profile-error") }
        state.savedMessage?.let { V4AcctNote(it, textTag = "profile-saved") }
        V4Section(title = appString(R.string.g2_account)) {
            V4ListRow(
                label = appString(R.string.v4_mine_username),
                trailing = V4RowTrailing.Value(user.accountName),
                modifier = Modifier.testTag("profile-account"),
            )
        }
    }
}

/** 头像确认框（原型 `profile/edit/avatar` 的确认层，版式同 `K.alert`）：200 方形裁剪预览、说明、取消 / 上传。 */
@Composable
private fun BoxScope.V4ProfileAvatarConfirm(
    visible: Boolean,
    bytes: ByteArray,
    errorMessage: String?,
    isUploading: Boolean,
    onCancel: () -> Unit,
    onConfirm: () -> Unit,
) {
    val colors = V4Theme.colors
    val bitmapState by
        androidx.compose.runtime.produceState<androidx.compose.ui.graphics.ImageBitmap?>(initialValue = null, bytes) {
            value =
                kotlinx.coroutines.withContext(kotlinx.coroutines.Dispatchers.IO) {
                    runCatching { BitmapFactory.decodeByteArray(bytes, 0, bytes.size)?.asImageBitmap() }.getOrNull()
                }
        }
    val bitmap = bitmapState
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
                .clickable(remember { MutableInteractionSource() }, indication = null, onClick = onCancel),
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
                .width(300.dp)
                .v4Glass(RoundedCornerShape(22.dp), opaqueWithoutSource = true)
                .clickable(remember { MutableInteractionSource() }, indication = null) {}
                .padding(start = 18.dp, end = 18.dp, top = 20.dp, bottom = 12.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Text(
                appString(R.string.avatar_preview_title),
                style = V4Theme.typography.lg.copy(fontWeight = FontWeight.SemiBold),
                color = colors.text,
                textAlign = TextAlign.Center,
                modifier = Modifier.padding(bottom = 6.dp),
            )
            Text(
                appString(R.string.avatar_preview_description),
                style = V4Theme.typography.sm.copy(lineHeight = V4Theme.typography.sm.fontSize * 1.5f),
                color = colors.textSecondary,
                textAlign = TextAlign.Center,
            )
            val previewModifier = Modifier.padding(top = 14.dp).size(200.dp).clip(V4Theme.shapes.md).testTag("profile-avatar-preview")
            if (bitmap != null) {
                Image(bitmap, contentDescription = null, contentScale = ContentScale.Crop, modifier = previewModifier)
            } else {
                Box(previewModifier.background(colors.controlTrack))
            }
            errorMessage?.let {
                Text(
                    it,
                    style = V4Theme.typography.sm,
                    color = colors.danger,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(top = 10.dp).testTag("profile-avatar-error"),
                )
            }
            Row(Modifier.fillMaxWidth().padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                V4ProfileDialogButton(
                    label = appString(R.string.cancel),
                    background = colors.neutralFill,
                    foreground = colors.text,
                    enabled = !isUploading,
                    onClick = onCancel,
                    modifier = Modifier.weight(1f).testTag("profile-avatar-cancel"),
                )
                V4ProfileDialogButton(
                    label = appString(v4ProfileAvatarConfirmLabel(isUploading)),
                    background = colors.accent,
                    foreground = colors.accentText,
                    enabled = !isUploading,
                    busy = isUploading,
                    onClick = onConfirm,
                    modifier = Modifier.weight(1f).testTag("profile-avatar-confirm"),
                )
            }
        }
    }
}

@Composable
private fun V4ProfileDialogButton(
    label: String,
    background: Color,
    foreground: Color,
    enabled: Boolean,
    onClick: () -> Unit,
    modifier: Modifier,
    busy: Boolean = false,
) {
    Row(
        modifier
            .height(44.dp)
            .alpha(if (enabled || busy) 1f else 0.5f)
            .background(background, RoundedCornerShape(22.dp))
            .clickable(remember { MutableInteractionSource() }, indication = null, enabled = enabled, role = Role.Button, onClick = onClick),
        horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (busy) V4Spinner(size = 14.dp)
        Text(label, style = V4Theme.typography.button, color = foreground, maxLines = 1)
    }
}

private suspend fun readAvatarPayload(context: Context, uri: Uri): ByteArray =
    withContext(Dispatchers.IO) {
        val contentType = context.contentResolver.getType(uri)?.lowercase() ?: error(AppText.string(R.string.g2_avatar_format_unknown))
        require(contentType in SUPPORTED_AVATAR_TYPES) { AppText.string(R.string.g2_avatar_format_unsupported) }
        val bytes =
            context.contentResolver.openInputStream(uri)?.use { input ->
                val output = ByteArrayOutputStream()
                val buffer = ByteArray(DEFAULT_BUFFER_SIZE)
                var total = 0
                while (true) {
                    val count = input.read(buffer)
                    if (count < 0) break
                    total += count
                    require(total <= MAX_AVATAR_BYTES) { AppText.string(R.string.g2_avatar_too_large) }
                    output.write(buffer, 0, count)
                }
                output.toByteArray()
            } ?: error(AppText.string(R.string.g2_avatar_read_failed))
        require(bytes.isNotEmpty()) { AppText.string(R.string.g2_avatar_file_empty) }
        cropAvatarPayload(bytes)
    }

internal fun cropAvatarPayload(bytes: ByteArray): ByteArray {
    val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
    BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
    require(bounds.outWidth > 0 && bounds.outHeight > 0)
    val options = BitmapFactory.Options().apply {
        inSampleSize = 1
        while (maxOf(bounds.outWidth, bounds.outHeight) / inSampleSize > 2048) inSampleSize *= 2
    }
    val decoded = requireNotNull(BitmapFactory.decodeByteArray(bytes, 0, bytes.size, options))
    val orientation = bytes.inputStream().use {
        runCatching { ExifInterface(it).getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL) }
            .getOrDefault(ExifInterface.ORIENTATION_NORMAL)
    }
    val matrix = Matrix().apply {
        when (orientation) {
            ExifInterface.ORIENTATION_FLIP_HORIZONTAL -> setScale(-1f, 1f)
            ExifInterface.ORIENTATION_ROTATE_180 -> setRotate(180f)
            ExifInterface.ORIENTATION_FLIP_VERTICAL -> setScale(1f, -1f)
            ExifInterface.ORIENTATION_TRANSPOSE -> { setRotate(90f); postScale(-1f, 1f) }
            ExifInterface.ORIENTATION_ROTATE_90 -> setRotate(90f)
            ExifInterface.ORIENTATION_TRANSVERSE -> { setRotate(270f); postScale(-1f, 1f) }
            ExifInterface.ORIENTATION_ROTATE_270 -> setRotate(270f)
        }
    }
    val source = Bitmap.createBitmap(decoded, 0, 0, decoded.width, decoded.height, matrix, true)
    if (source !== decoded) decoded.recycle()
    val edge = minOf(source.width, source.height)
    val crop = Bitmap.createBitmap(source, (source.width - edge) / 2, (source.height - edge) / 2, edge, edge)
    val scaled = Bitmap.createScaledBitmap(crop, minOf(edge, 1024), minOf(edge, 1024), true)
    return try {
        ByteArrayOutputStream().use { output ->
            check(scaled.compress(Bitmap.CompressFormat.JPEG, 90, output))
            output.toByteArray()
        }
    } finally {
        if (scaled !== crop) scaled.recycle()
        if (crop !== source) crop.recycle()
        source.recycle()
    }
}

private const val MAX_AVATAR_BYTES = 5 * 1024 * 1024
private val SUPPORTED_AVATAR_TYPES = setOf("image/png", "image/jpeg", "image/jpg", "image/webp", "image/gif", "image/heic", "image/heif")
