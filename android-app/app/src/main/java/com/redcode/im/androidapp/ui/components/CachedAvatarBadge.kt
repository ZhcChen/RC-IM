package com.redcode.im.androidapp.ui.components

import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import com.redcode.im.androidapp.data.media.AvatarCacheRepository

enum class CachedAvatarKind {
    CurrentUser,
    User,
    Room,
}

@Composable
fun CachedAvatarBadge(
    kind: CachedAvatarKind,
    entityId: String?,
    objectKey: String?,
    label: String,
    token: String,
    avatarCacheRepository: AvatarCacheRepository?,
    modifier: Modifier = Modifier,
    size: Dp = 40.dp,
    shape: Shape = RoundedCornerShape(14.dp),
    toneSeed: String? = null,
    backgroundColor: Color? = null,
) {
    val normalizedObjectKey = objectKey?.takeIf { it.isNotBlank() }
    val normalizedEntityId = entityId?.takeIf { it.isNotBlank() }
    val latestToken by androidx.compose.runtime.rememberUpdatedState(token)
    val pixelBucket = if (size.value <= 44f) 144 else 192
    val memoryKey =
        if (normalizedObjectKey != null && normalizedEntityId != null) {
            "avatar:$kind|$normalizedEntityId|$normalizedObjectKey|$pixelBucket"
        } else {
            null
        }
    var imageBitmap by remember(memoryKey) {
        mutableStateOf(com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memoryKey))
    }

    LaunchedEffect(kind, normalizedEntityId, normalizedObjectKey, memoryKey, avatarCacheRepository) {
        val key = normalizedObjectKey
        val id = normalizedEntityId
        if (key == null || id == null || memoryKey == null) {
            imageBitmap = null
            return@LaunchedEffect
        }
        com.redcode.im.androidapp.data.media.DecodedImageMemoryCache.get(memoryKey)?.let {
            imageBitmap = it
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
        imageBitmap = decoded
    }
    val toneSeedValue = toneSeed?.takeIf { it.isNotBlank() } ?: normalizedEntityId
    val toneColor = backgroundColor ?: toneSeedValue?.let(::avatarToneColor)
    val initial = label.trim().take(1).uppercase().ifBlank { "R" }
    val currentBitmap = imageBitmap
    val avatarBackground =
        if (currentBitmap == null && toneColor != null) {
            Modifier.background(toneColor)
        } else {
            Modifier.background(MaterialTheme.colorScheme.primaryContainer)
        }

    Box(
        modifier =
            modifier
                .size(size)
                .clip(shape)
                .then(avatarBackground)
                .testTag("cached-avatar-${kind.name.lowercase()}-${normalizedEntityId.orEmpty()}"),
        contentAlignment = Alignment.Center,
    ) {
        if (currentBitmap != null) {
            Image(
                bitmap = currentBitmap,
                contentDescription = label.ifBlank { "avatar" },
                modifier = Modifier.fillMaxSize(),
                contentScale = ContentScale.Crop,
            )
        } else {
            Text(
                text = initial,
                color = if (toneColor != null || backgroundColor != null) Color.White else MaterialTheme.colorScheme.onPrimaryContainer,
                fontWeight = FontWeight.Bold,
            )
        }
    }
}

/** 头像纯色映射：与设计源 tone 同族，去掉渐变，按稳定 seed hash 选取。 */
internal val avatarTonePalette: List<Color> =
    listOf(
        Color(0xFF7A73FF),
        Color(0xFFE8823F),
        Color(0xFF2563EB),
        Color(0xFFC43F8D),
        Color(0xFF14B8A6),
        Color(0xFF0F9D58),
        Color(0xFF8B5CF6),
        Color(0xFF64748B),
    )

internal fun avatarToneColor(seed: String): Color =
    avatarTonePalette[(seed.hashCode() and Int.MAX_VALUE) % avatarTonePalette.size]
